/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Other removable devices configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *
 *          Copyright 2021-2022 Cacodemon345
 *          Copyright 2021 Joakim L. Gilje
 */
#include <cstdint>
#include <cstdio>

extern "C" {
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/scsi_device.h>
#include <86box/mo.h>
#include <86box/hdd.h>
#include <86box/rdisk.h>
#include <86box/scsi_tape.h>
#include <86box/md.h>
}

#include "qt_settings_completer.hpp"

#include "qt_settingsotherremovable.hpp"
#include "ui_qt_settingsotherremovable.h"

#include "qt_models_common.hpp"
#include "qt_harddrive_common.hpp"
#include "qt_drive_list.hpp"
#include "qt_drivetreeview.hpp"
#include "qt_settings_bus_tracking.hpp"
#include "qt_preferences.hpp"
#include "qt_defs.hpp"

static QString
moDriveTypeName(int i)
{
    return QString("%1 %2 %3").arg(mo_drive_types[i].vendor, mo_drive_types[i].model, mo_drive_types[i].revision);
}

static QString
rdiskDriveTypeName(int i)
{
    return QString("%1 %2 %3").arg(rdisk_drive_types[i].vendor, rdisk_drive_types[i].model, rdisk_drive_types[i].revision);
}

static QString
mdDriveTypeName(int i)
{
    return QString("%1 %2 %3").arg(md_drive_types[i].vendor, md_drive_types[i].model, md_drive_types[i].revision);
}

static void
setMDType(QAbstractItemModel *model, const QModelIndex &idx, uint32_t type)
{
    auto i = idx.siblingAtColumn(1);
    if (idx.siblingAtColumn(0).data(Qt::UserRole).toUInt() == MD_BUS_DISABLED)
        model->setData(i, QCoreApplication::translate("", "None"));
    else
        model->setData(i, mdDriveTypeName(type));
    model->setData(i, type, Qt::UserRole);
}

static QString
tapeDriveTypeName(int i)
{
    return QString("%1 %2 %3").arg(tape_drive_types[i].vendor, tape_drive_types[i].model, tape_drive_types[i].revision);
}

static bool
tapeTypeBusCompatible(int bus, uint32_t type)
{
    if (type >= KNOWN_TAPE_DRIVE_TYPES)
        return false;

    switch (tape_drive_types[type].drive_type) {
        case TAPE_DRIVE_TYPE_SCSI_ATAPI:
            return (bus == TAPE_BUS_ATAPI) || (bus == TAPE_BUS_SCSI);
        case TAPE_DRIVE_TYPE_FDC:
            return (bus == TAPE_BUS_FDC);
        case TAPE_DRIVE_TYPE_LPT:
            return (bus == TAPE_BUS_LPT);
        default:
            return false;
    }
}

static int
firstCompatibleTapeType(int bus)
{
    for (uint32_t i = 0; i < KNOWN_TAPE_DRIVE_TYPES; i++) {
        if (tapeTypeBusCompatible(bus, i))
            return (int) i;
    }

    return 0;
}

/* Whether a removable disk drive type belongs on a bus, from its drive_type in rdisk.h. */
static bool
rdiskTypeBusCompatible(int bus, uint32_t type)
{
    if (type >= KNOWN_RDISK_DRIVE_TYPES)
        return false;

    const int drive_type = rdisk_drive_types[type].drive_type;

    /* On bus LPT an ATAPI drive sits behind one of the IDE bridges. */
    if ((bus == RDISK_BUS_LPT) && rdisk_drive_type_supports_bus(drive_type, RDISK_BUS_ATAPI))
        return true;

    return rdisk_drive_type_supports_bus(drive_type, (uint8_t) bus) != 0;
}

static int
firstCompatibleRDiskType(int bus)
{
    for (uint32_t i = 0; i < KNOWN_RDISK_DRIVE_TYPES; i++) {
        if (rdiskTypeBusCompatible(bus, i))
            return (int) i;
    }

    return 0;
}

/* On bus LPT the list's channel is the port and, above it, the bridge. */
static bool
rdiskOwnChip(uint32_t type)
{
    return (type == RDISK_TYPE_ZIP_100) || (type == RDISK_TYPE_ZIP_100_PLUS) || (type == RDISK_TYPE_ZIP_250);
}


/* A Zip drive on bus LPT has its own bridge chip: of each port only the
   Shuttle EPAT entry can be chosen, and a selected other bridge of that
   port becomes it. Returns whether the selection changed. */
static bool
restrictRDiskBridges(QComboBox *cbox, int bus, uint32_t type)
{
    if ((bus != RDISK_BUS_LPT) || !rdiskOwnChip(type))
        return false;

    auto *model = qobject_cast<QStandardItemModel *>(cbox->model());
    for (int row = 0; row < model->rowCount(); row++) {
        auto *item = model->item(row);
        if (item && ((item->data(Qt::UserRole).toUInt() >> 2) != HDD_LPT_EPAT))
            item->setEnabled(false);
    }

    if (cbox->currentIndex() < 0)
        return false;
    const uint32_t channel = cbox->currentData().toUInt();
    if ((channel >> 2) == HDD_LPT_EPAT)
        return false;
    const auto match = model->match(model->index(0, 0), Qt::UserRole, (channel & 3) | (HDD_LPT_EPAT << 2));
    if (match.isEmpty())
        return false;
    cbox->setCurrentIndex(match.first().row());
    return true;
}

/* What the bus tracking counts: on bus LPT only the port. */
static int
rdiskTrackChannel(int bus, int channel)
{
    return (bus == RDISK_BUS_LPT) ? (channel & 3) : channel;
}

static uint8_t
rdiskListChannel(const rdisk_drive_t *drv)
{
    return (drv->bus_type == RDISK_BUS_LPT) ? (uint8_t) (drv->res | (drv->lpt_bridge << 2)) : drv->res;
}


QIcon
SettingsOtherRemovable::rdiskIconForType(uint32_t type) const
{
    switch (type) {
        case RDISK_TYPE_ZIP_100:
        case RDISK_TYPE_ZIP_100_PLUS:
        case RDISK_TYPE_ZIP_250:
        case RDISK_TYPE_ZIP_750:
            return zip_icon;
        case RDISK_TYPE_JAZ_1GB:
        case RDISK_TYPE_JAZ_2GB:
            return jaz_icon;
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
            return syquest_icon;
        default:
            return rdisk_icon;
    }
}

void
SettingsOtherRemovable::setMOBus(QAbstractItemModel *model, const QModelIndex &idx, uint8_t bus, uint8_t channel)
{
    QIcon icon;
    switch (bus) {
        case MO_BUS_DISABLED:
            icon = mo_disabled_icon;
            break;
        case MO_BUS_ATAPI:
        case MO_BUS_SCSI:
            icon = mo_icon;
            break;

        default:
            break;
    }

    auto i = idx.siblingAtColumn(0);
    /* The controller is named on the group row. */
    model->setData(i, Harddrives::channelName(bus, channel));
    model->setData(i, bus, Qt::UserRole);
    model->setData(i, channel, Qt::UserRole + 1);
    model->setData(i, icon, Qt::DecorationRole);
}

void
SettingsOtherRemovable::setMDBus(QAbstractItemModel *model, const QModelIndex &idx, uint8_t bus, uint8_t channel)
{
    auto i = idx.siblingAtColumn(0);
    /* The controller is named on the group row. */
    model->setData(i, Harddrives::channelName(bus, channel));
    model->setData(i, bus, Qt::UserRole);
    model->setData(i, channel, Qt::UserRole + 1);
    model->setData(i, (bus == MD_BUS_DISABLED) ? md_disabled_icon : md_icon, Qt::DecorationRole);
}

void
SettingsOtherRemovable::setRDiskBus(QAbstractItemModel *model, const QModelIndex &idx, uint8_t bus, uint32_t type, uint8_t channel)
{
    QIcon icon;
    switch (bus) {
        case RDISK_BUS_DISABLED:
            icon = rdisk_disabled_icon;
            break;
        case RDISK_BUS_IDE:
        case RDISK_BUS_ATAPI:
        case RDISK_BUS_SCSI:
        case RDISK_BUS_LPT:
            icon = rdiskIconForType(type);
            break;

        default:
            break;
    }

    auto i = idx.siblingAtColumn(0);
    model->setData(i, Harddrives::channelName(bus, channel));
    model->setData(i, bus, Qt::UserRole);
    model->setData(i, channel, Qt::UserRole + 1);
    model->setData(i, icon, Qt::DecorationRole);
}

void
SettingsOtherRemovable::setTapeBus(QAbstractItemModel *model, const QModelIndex &idx, uint8_t bus, uint8_t channel)
{
    QIcon icon;
    switch (bus) {
        case TAPE_BUS_DISABLED:
            icon = tape_disabled_icon;
            break;
        case TAPE_BUS_ATAPI:
        case TAPE_BUS_SCSI:
        case TAPE_BUS_FDC:
        case TAPE_BUS_LPT:
            icon = tape_icon;
            break;

        default:
            break;
    }

    auto i = idx.siblingAtColumn(0);
    /* The controller is named on the group row. */
    model->setData(i, Harddrives::channelName(bus, channel));
    model->setData(i, bus, Qt::UserRole);
    model->setData(i, channel, Qt::UserRole + 1);
    model->setData(i, icon, Qt::DecorationRole);
}

static void
setTapeType(QAbstractItemModel *model, const QModelIndex &idx, uint32_t type)
{
    auto i = idx.siblingAtColumn(1);
    if (idx.siblingAtColumn(0).data(Qt::UserRole).toUInt() == TAPE_BUS_DISABLED)
        model->setData(i, QCoreApplication::translate("", "None"));
    else
        model->setData(i, tapeDriveTypeName(type));
    model->setData(i, type, Qt::UserRole);
}

static void
setMOType(QAbstractItemModel *model, const QModelIndex &idx, uint32_t type)
{
    auto i = idx.siblingAtColumn(1);
    if (idx.siblingAtColumn(0).data(Qt::UserRole).toUInt() == MO_BUS_DISABLED)
        model->setData(i, QCoreApplication::translate("", "None"));
    else
        model->setData(i, moDriveTypeName(type));
    model->setData(i, type, Qt::UserRole);
}

void
SettingsOtherRemovable::setRDiskType(QAbstractItemModel *model, const QModelIndex &idx, uint8_t bus, uint32_t type)
{
    QIcon icon;
    switch (bus) {
        case RDISK_BUS_DISABLED:
            icon = rdisk_disabled_icon;
            break;
        case RDISK_BUS_IDE:
        case RDISK_BUS_ATAPI:
        case RDISK_BUS_SCSI:
        case RDISK_BUS_LPT:
            icon = rdiskIconForType(type);
            break;

        default:
            break;
    }

    auto i = idx.siblingAtColumn(0);
    model->setData(i, icon, Qt::DecorationRole);

    i = idx.siblingAtColumn(1);
    if (idx.siblingAtColumn(0).data(Qt::UserRole).toUInt() == RDISK_BUS_DISABLED)
        model->setData(i, QCoreApplication::translate("", "None"));
    else
        model->setData(i, rdiskDriveTypeName(type));
    model->setData(i, type, Qt::UserRole);
}

SettingsOtherRemovable::SettingsOtherRemovable(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsOtherRemovable)
{
    ui->setupUi(this);
    Harddrives::widenPopup(ui->comboBoxMOChannel);
    Harddrives::widenPopup(ui->comboBoxRDiskChannel);
    Harddrives::widenPopup(ui->comboBoxTapeChannel);

    scMOType                        = new SettingsCompleter(ui->comboBoxMOType, nullptr);
    scRDiskType                     = new SettingsCompleter(ui->comboBoxRDiskType, nullptr);

    scTapeType                      = new SettingsCompleter(ui->comboBoxTapeType, nullptr);

    mo_disabled_icon = QIcon(":/settings/qt/icons/mo_disabled.ico");
    mo_icon          = QIcon(":/settings/qt/icons/mo.ico");

    Harddrives::populateRemovableBuses(ui->comboBoxMOBus->model());
    ui->comboBoxMOBus->model()->removeRows(3, ui->comboBoxMOBus->model()->rowCount() - 3);
    auto *model = ui->comboBoxMOType->model();
    {
        Models::Batch typeRows(model);
        for (uint32_t i = 0; i < KNOWN_MO_DRIVE_TYPES; i++) {
            typeRows.add(moDriveTypeName(i), i);
            scMOType->addDevice(nullptr, moDriveTypeName(i));
        }
    }

    model = new QStandardItemModel(0, 2, this);
    ui->treeViewMO->setModel(model);
    model->setHeaderData(0, Qt::Horizontal, tr("Channel"));
    model->setHeaderData(1, Qt::Horizontal, tr("Type"));
    /* A row for each drive, by its slot in mo_drives[]. */
    for (int i = 0; i < MO_NUM; i++) {
        if (mo_drives[i].bus_type == MO_BUS_DISABLED)
            continue;
        auto idx = ui->treeViewMO->addDrive(i);
        setMOBus(model, idx, mo_drives[i].bus_type, mo_drives[i].res);
        setMOType(model, idx.siblingAtColumn(1), mo_drives[i].type);
        Harddrives::busTrackClass->device_track(1, DEV_MO, mo_drives[i].bus_type, mo_drives[i].bus_type == MO_BUS_ATAPI ? mo_drives[i].ide_channel : mo_drives[i].scsi_device_id);
    }

    for (int i = 0; i < model->columnCount(); i++)
        ui->treeViewMO->resizeColumnToContents(i);

    connect(ui->treeViewMO, &DriveTreeView::currentDriveChanged, this, &SettingsOtherRemovable::onMORowChanged);
    auto *moList = new Harddrives::DriveList(ui->treeViewMO, ui->moControls, tr("Add a new magneto-optical drive"),
        DEV_MO, MO_NUM, ui->comboBoxMOBus, [](QComboBox &types, int) {
        for (uint32_t i = 0; i < KNOWN_MO_DRIVE_TYPES; ++i)
            types.addItem(moDriveTypeName(i), i);
    }, [this](const QModelIndex &idx, int bus, int channel, int type) {
        auto *model = ui->treeViewMO->model();
        setMOBus(model, idx, bus, channel);
        setMOType(model, idx, type);
    });
    moList->changed = [this] { emit moChannelChanged(); };

    rdisk_disabled_icon = QIcon(":/settings/qt/icons/rdisk_disabled.ico");
    rdisk_icon          = QIcon(":/settings/qt/icons/rdisk.ico");
    zip_icon            = QIcon(":/settings/qt/icons/zip.ico");
    jaz_icon            = QIcon(":/settings/qt/icons/jaz.ico");
    syquest_icon        = QIcon(":/settings/qt/icons/syquest.ico");

    Harddrives::populateRemovableBuses(ui->comboBoxRDiskBus->model());
    {
        /* Native ATA cartridge drives (the SyQuest EZ135A and EZ230A). */
        auto *busModel = ui->comboBoxRDiskBus->model();
        int   row      = busModel->rowCount();
        busModel->insertRows(row, 1);
        busModel->setData(busModel->index(row, 0), "IDE");
        busModel->setData(busModel->index(row, 0), RDISK_BUS_IDE, Qt::UserRole);
    }
    model = ui->comboBoxRDiskType->model();
    {
        Models::Batch typeRows(model);
        for (uint32_t i = 0; i < KNOWN_RDISK_DRIVE_TYPES; i++) {
            typeRows.add(rdiskDriveTypeName(i), i);
            scRDiskType->addDevice(nullptr, rdiskDriveTypeName(i));
        }
    }

    model = new QStandardItemModel(0, 2, this);
    ui->treeViewRDisk->setModel(model);
    model->setHeaderData(0, Qt::Horizontal, tr("Channel"));
    model->setHeaderData(1, Qt::Horizontal, tr("Type"));
    /* A row for each drive, by its slot in rdisk_drives[]. */
    for (int i = 0; i < RDISK_NUM; i++) {
        if (rdisk_drives[i].bus_type == RDISK_BUS_DISABLED)
            continue;
        auto idx = ui->treeViewRDisk->addDrive(i);
        setRDiskBus(model, idx, rdisk_drives[i].bus_type, rdisk_drives[i].type, rdiskListChannel(&rdisk_drives[i]));
        setRDiskType(model, idx.siblingAtColumn(1), rdisk_drives[i].bus_type, rdisk_drives[i].type);
        Harddrives::busTrackClass->device_track(1, DEV_RDISK, rdisk_drives[i].bus_type,
                                                ((rdisk_drives[i].bus_type == RDISK_BUS_ATAPI) || (rdisk_drives[i].bus_type == RDISK_BUS_IDE)) ?
                                                rdisk_drives[i].ide_channel : rdisk_drives[i].scsi_device_id);
    }


    for (int i = 0; i < model->columnCount(); i++)
        ui->treeViewRDisk->resizeColumnToContents(i);

    connect(ui->treeViewRDisk, &DriveTreeView::currentDriveChanged, this, &SettingsOtherRemovable::onRDiskRowChanged);
    auto *rdiskList = new Harddrives::DriveList(ui->treeViewRDisk, ui->rdiskControls, tr("Add a new removable disk drive"),
        DEV_RDISK, RDISK_NUM, ui->comboBoxRDiskBus, [](QComboBox &types, int bus) {
        for (uint32_t i = 0; i < KNOWN_RDISK_DRIVE_TYPES; ++i)
            if (rdiskTypeBusCompatible(bus, i))
                types.addItem(rdiskDriveTypeName(i), i);
    }, [this](const QModelIndex &idx, int bus, int channel, int type) {
        auto *model = ui->treeViewRDisk->model();
        if (bus == RDISK_BUS_LPT && rdiskOwnChip(type))
            channel = (channel & 3) | (HDD_LPT_EPAT << 2);
        setRDiskBus(model, idx, bus, type, channel);
        setRDiskType(model, idx, bus, type);
    });
    rdiskList->restrictChannels = restrictRDiskBridges;
    rdiskList->changed = [this] { emit rdiskChannelChanged(); };

    tape_disabled_icon = QIcon(":/settings/qt/icons/tape_disabled.ico");
    tape_icon          = QIcon(":/settings/qt/icons/tape.ico");

    Harddrives::populateRemovableBuses(ui->comboBoxTapeBus->model());
    {
        auto *busModel = ui->comboBoxTapeBus->model();
        int   row      = busModel->rowCount();
        busModel->insertRows(row, 1);
        busModel->setData(busModel->index(row, 0), "FDC");
        busModel->setData(busModel->index(row, 0), TAPE_BUS_FDC, Qt::UserRole);
    }
    model = ui->comboBoxTapeType->model();
    {
        Models::Batch typeRows(model);
        for (uint32_t i = 0; i < KNOWN_TAPE_DRIVE_TYPES; i++) {
            typeRows.add(tapeDriveTypeName(i), i);
            scTapeType->addDevice(nullptr, tapeDriveTypeName(i));
        }
    }

    model = new QStandardItemModel(0, 2, this);
    ui->treeViewTape->setModel(model);
    model->setHeaderData(0, Qt::Horizontal, tr("Channel"));
    model->setHeaderData(1, Qt::Horizontal, tr("Type"));
    /* A row for each drive, by its slot in tape_drives[]. */
    for (int i = 0; i < TAPE_NUM; i++) {
        if (tape_drives[i].bus_type == TAPE_BUS_DISABLED)
            continue;
        auto idx = ui->treeViewTape->addDrive(i);
        setTapeBus(model, idx, tape_drives[i].bus_type, tape_drives[i].res);
        setTapeType(model, idx.siblingAtColumn(1), tape_drives[i].type);
        Harddrives::busTrackClass->device_track(1, DEV_TAPE, tape_drives[i].bus_type, tape_drives[i].res);
    }

    for (int i = 0; i < model->columnCount(); i++)
        ui->treeViewTape->resizeColumnToContents(i);

    connect(ui->treeViewTape, &DriveTreeView::currentDriveChanged, this, &SettingsOtherRemovable::onTapeRowChanged);
    auto *tapeList = new Harddrives::DriveList(ui->treeViewTape, ui->tapeControls, tr("Add a new tape drive"),
        DEV_TAPE, TAPE_NUM, ui->comboBoxTapeBus, [](QComboBox &types, int bus) {
        for (uint32_t i = 0; i < KNOWN_TAPE_DRIVE_TYPES; ++i)
            if (tapeTypeBusCompatible(bus, i))
                types.addItem(tapeDriveTypeName(i), i);
    }, [this](const QModelIndex &idx, int bus, int channel, int type) {
        auto *model = ui->treeViewTape->model();
        setTapeBus(model, idx, bus, channel);
        setTapeType(model, idx, type);
    });
    tapeList->changed = [this] { emit tapeChannelChanged(); };

    /* MD DATA drives are SCSI only. */
    Harddrives::widenPopup(ui->comboBoxMDChannel);

    md_disabled_icon = QIcon(":/settings/qt/icons/mo_disabled.ico");
    md_icon          = QIcon(":/settings/qt/icons/mo.ico");

    Harddrives::populateRemovableBuses(ui->comboBoxMDBus->model());
    {
        auto *busModel = ui->comboBoxMDBus->model();
        for (int row = busModel->rowCount() - 1; row >= 0; row--) {
            const uint bus = busModel->index(row, 0).data(Qt::UserRole).toUInt();
            if ((bus != MD_BUS_DISABLED) && (bus != MD_BUS_SCSI))
                busModel->removeRows(row, 1);
        }
    }
    model = ui->comboBoxMDType->model();
    {
        Models::Batch typeRows(model);
        for (uint32_t i = 0; i < KNOWN_MD_DRIVE_TYPES; i++)
            typeRows.add(mdDriveTypeName(i), i);
    }

    model = new QStandardItemModel(0, 2, this);
    ui->treeViewMD->setModel(model);
    model->setHeaderData(0, Qt::Horizontal, tr("Channel"));
    model->setHeaderData(1, Qt::Horizontal, tr("Type"));
    /* A row for each drive, by its slot in md_drives[]. */
    for (int i = 0; i < MD_NUM; i++) {
        if (md_drives[i].bus_type == MD_BUS_DISABLED)
            continue;
        auto idx = ui->treeViewMD->addDrive(i);
        setMDBus(model, idx, md_drives[i].bus_type, md_drives[i].scsi_device_id);
        setMDType(model, idx.siblingAtColumn(1), md_drives[i].type);
        Harddrives::busTrackClass->device_track(1, DEV_MD, md_drives[i].bus_type, md_drives[i].scsi_device_id);
    }

    for (int i = 0; i < model->columnCount(); i++)
        ui->treeViewMD->resizeColumnToContents(i);

    connect(ui->treeViewMD, &DriveTreeView::currentDriveChanged, this, &SettingsOtherRemovable::onMDRowChanged);
    auto *mdList = new Harddrives::DriveList(ui->treeViewMD, ui->mdControls, tr("Add a new MD DATA drive"),
        DEV_MD, MD_NUM, ui->comboBoxMDBus, [](QComboBox &types, int) {
        for (uint32_t i = 0; i < KNOWN_MD_DRIVE_TYPES; ++i)
            types.addItem(mdDriveTypeName(i), i);
    }, [this](const QModelIndex &idx, int bus, int channel, int type) {
        auto *model = ui->treeViewMD->model();
        setMDBus(model, idx, bus, channel);
        setMDType(model, idx, type);
    });
    mdList->changed = [this] { emit mdChannelChanged(); };
}

SettingsOtherRemovable::~SettingsOtherRemovable()
{
    delete scTapeType;

    delete scMOType;
    delete scRDiskType;

    delete ui;
}

int
SettingsOtherRemovable::changed()
{
    int has_changed = 0;

    /* Each slot against its drive, wherever the drive is shown; an empty
       slot against a disabled drive. */
    for (uint8_t i = 0; i < MO_NUM; i++) {
        const auto idx = ui->treeViewMO->driveInSlot(i);
        if (!idx.isValid()) {
            has_changed |= (mo_drives[i].bus_type != MO_BUS_DISABLED);
            continue;
        }
        has_changed |= (mo_drives[i].bus_type != idx.data(Qt::UserRole).toUInt());
        has_changed |= (mo_drives[i].res      != idx.data(Qt::UserRole + 1).toUInt());
        has_changed |= (mo_drives[i].type     != idx.siblingAtColumn(1).data(Qt::UserRole).toUInt());
    }

    for (uint8_t i = 0; i < RDISK_NUM; i++) {
        const auto idx = ui->treeViewRDisk->driveInSlot(i);
        if (!idx.isValid()) {
            has_changed |= (rdisk_drives[i].bus_type != RDISK_BUS_DISABLED);
            continue;
        }
        has_changed |= (rdisk_drives[i].bus_type != idx.data(Qt::UserRole).toUInt());
        has_changed |= (rdiskListChannel(&rdisk_drives[i]) != idx.data(Qt::UserRole + 1).toUInt());
        has_changed |= (rdisk_drives[i].type     != idx.siblingAtColumn(1).data(Qt::UserRole).toUInt());
    }

    for (uint8_t i = 0; i < TAPE_NUM; i++) {
        const auto idx = ui->treeViewTape->driveInSlot(i);
        if (!idx.isValid()) {
            has_changed |= (tape_drives[i].bus_type != TAPE_BUS_DISABLED);
            continue;
        }
        has_changed |= (tape_drives[i].bus_type != idx.data(Qt::UserRole).toUInt());
        has_changed |= (tape_drives[i].res      != idx.data(Qt::UserRole + 1).toUInt());
        has_changed |= (tape_drives[i].type     != idx.siblingAtColumn(1).data(Qt::UserRole).toUInt());
    }

    for (uint8_t i = 0; i < MD_NUM; i++) {
        const auto idx = ui->treeViewMD->driveInSlot(i);
        if (!idx.isValid()) {
            has_changed |= (md_drives[i].bus_type != MD_BUS_DISABLED);
            continue;
        }
        has_changed |= (md_drives[i].bus_type       != idx.data(Qt::UserRole).toUInt());
        has_changed |= (md_drives[i].scsi_device_id != idx.data(Qt::UserRole + 1).toUInt());
        has_changed |= (md_drives[i].type           != idx.siblingAtColumn(1).data(Qt::UserRole).toUInt());
    }

    return has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) : 0;
}

void
SettingsOtherRemovable::restore()
{
}

void
SettingsOtherRemovable::save(int soft)
{
    if (soft)
        return;

    /* By slot, so that the grouping does not renumber the drives. A drive
       removed leaves its slot disabled. */
    for (uint8_t i = 0; i < MO_NUM; i++) {
        const auto idx    = ui->treeViewMO->driveInSlot(i);
        mo_drives[i].fp   = NULL;
        mo_drives[i].priv = NULL;
        if (!idx.isValid()) {
            if (mo_drives[i].bus_type != MO_BUS_DISABLED) {
                mo_drives[i].bus_type = MO_BUS_DISABLED;
                mo_drives[i].res      = 0;
                mo_drives[i].type     = 0;
            }
            continue;
        }
        mo_drives[i].bus_type = idx.data(Qt::UserRole).toUInt();
        mo_drives[i].res      = idx.data(Qt::UserRole + 1).toUInt();
        mo_drives[i].type     = idx.siblingAtColumn(1).data(Qt::UserRole).toUInt();
    }

    for (uint8_t i = 0; i < RDISK_NUM; i++) {
        const auto idx       = ui->treeViewRDisk->driveInSlot(i);
        rdisk_drives[i].fp   = NULL;
        rdisk_drives[i].priv = NULL;
        if (!idx.isValid()) {
            if (rdisk_drives[i].bus_type != RDISK_BUS_DISABLED) {
                rdisk_drives[i].bus_type   = RDISK_BUS_DISABLED;
                rdisk_drives[i].res        = 0;
                rdisk_drives[i].type       = 0;
                rdisk_drives[i].lpt_bridge = HDD_LPT_EPAT;
            }
            continue;
        }
        rdisk_drives[i].bus_type = idx.data(Qt::UserRole).toUInt();
        rdisk_drives[i].res      = idx.data(Qt::UserRole + 1).toUInt();
        rdisk_drives[i].type     = idx.siblingAtColumn(1).data(Qt::UserRole).toUInt();
        rdisk_drives[i].lpt_bridge = HDD_LPT_EPAT;
        if (rdisk_drives[i].bus_type == RDISK_BUS_LPT) {
            if (!rdiskOwnChip(rdisk_drives[i].type))
                rdisk_drives[i].lpt_bridge = rdisk_drives[i].res >> 2;
            rdisk_drives[i].res &= 3;
        }
    }

    for (uint8_t i = 0; i < TAPE_NUM; i++) {
        const auto idx      = ui->treeViewTape->driveInSlot(i);
        tape_drives[i].fp   = NULL;
        tape_drives[i].priv = NULL;
        if (!idx.isValid()) {
            if (tape_drives[i].bus_type != TAPE_BUS_DISABLED) {
                tape_drives[i].bus_type = TAPE_BUS_DISABLED;
                tape_drives[i].res      = 0;
                tape_drives[i].type     = 0;
            }
            continue;
        }
        tape_drives[i].bus_type = idx.data(Qt::UserRole).toUInt();
        tape_drives[i].res      = idx.data(Qt::UserRole + 1).toUInt();
        tape_drives[i].type     = idx.siblingAtColumn(1).data(Qt::UserRole).toUInt();
    }

    for (uint8_t i = 0; i < MD_NUM; i++) {
        const auto idx    = ui->treeViewMD->driveInSlot(i);
        md_drives[i].fp   = NULL;
        md_drives[i].priv = NULL;
        if (!idx.isValid()) {
            if (md_drives[i].bus_type != MD_BUS_DISABLED) {
                md_drives[i].bus_type       = MD_BUS_DISABLED;
                md_drives[i].scsi_device_id = 0;
                md_drives[i].type           = 0;
            }
            continue;
        }
        md_drives[i].bus_type       = idx.data(Qt::UserRole).toUInt();
        md_drives[i].scsi_device_id = idx.data(Qt::UserRole + 1).toUInt();
        md_drives[i].type           = idx.siblingAtColumn(1).data(Qt::UserRole).toUInt();
    }
}

void
SettingsOtherRemovable::onMORowChanged(const QModelIndex &current)
{
    if (!current.isValid())
        return;
    uint8_t bus     = current.siblingAtColumn(0).data(Qt::UserRole).toUInt();
    uint8_t channel = current.siblingAtColumn(0).data(Qt::UserRole + 1).toUInt();
    uint8_t type    = current.siblingAtColumn(1).data(Qt::UserRole).toUInt();

    ui->comboBoxMOBus->setCurrentIndex(-1);
    const int busIndex = ui->comboBoxMOBus->findData(bus);
    if (busIndex >= 0)
        ui->comboBoxMOBus->setCurrentIndex(busIndex);

    {
        /* A drive whose channel is not listed shows none. */
        const QSignalBlocker channelBlocker(ui->comboBoxMOChannel);
        ui->comboBoxMOChannel->setCurrentIndex(ui->comboBoxMOChannel->findData(channel));
    }
    ui->comboBoxMOType->setCurrentIndex(type);
    enableCurrentlySelectedChannel_MO();
}

void
SettingsOtherRemovable::onRDiskRowChanged(const QModelIndex &current)
{
    if (!current.isValid())
        return;
    uint8_t bus     = current.siblingAtColumn(0).data(Qt::UserRole).toUInt();
    uint8_t channel = current.siblingAtColumn(0).data(Qt::UserRole + 1).toUInt();
    uint8_t type    = current.siblingAtColumn(1).data(Qt::UserRole).toUInt();

    ui->comboBoxRDiskBus->setCurrentIndex(-1);
    const int busIndex = ui->comboBoxRDiskBus->findData(bus);
    if (busIndex >= 0)
        ui->comboBoxRDiskBus->setCurrentIndex(busIndex);

    {
        /* A drive whose channel is not listed shows none. */
        const QSignalBlocker channelBlocker(ui->comboBoxRDiskChannel);
        ui->comboBoxRDiskChannel->setCurrentIndex(ui->comboBoxRDiskChannel->findData(channel));
    }
    ui->comboBoxRDiskType->setCurrentIndex(type);
    updateRDiskTypeCombo();
    enableCurrentlySelectedChannel_RDisk();
    restrictRDiskBridges(ui->comboBoxRDiskChannel, bus, type);
}

/* The machine, controllers, sound cards and ports chosen on other pages
   decide who owns each channel: bring the groups up to date. */
void
SettingsOtherRemovable::showEvent(QShowEvent *event)
{
    ui->treeViewMO->regroup();
    ui->treeViewRDisk->regroup();
    ui->treeViewTape->regroup();
    ui->treeViewMD->regroup();
    reloadBusChannels_MO();
    reloadBusChannels_RDisk();
    reloadBusChannels_Tape();
    reloadBusChannels_MD();
    QWidget::showEvent(event);
}

void
SettingsOtherRemovable::reloadBusChannels_MO()
{
    auto selected = ui->comboBoxMOChannel->currentIndex();
    Harddrives::populateBusChannels(ui->comboBoxMOChannel->model(),
                                    ui->comboBoxMOBus->currentData().toInt(), Harddrives::busTrackClass);
    ui->comboBoxMOChannel->setCurrentIndex(selected);
    enableCurrentlySelectedChannel_MO();
}

void
SettingsOtherRemovable::reloadBusChannels_RDisk()
{
    auto selected = ui->comboBoxRDiskChannel->currentIndex();
    Harddrives::populateBusChannels(ui->comboBoxRDiskChannel->model(),
                                    ui->comboBoxRDiskBus->currentData().toInt(), Harddrives::busTrackClass,
                                    Harddrives::LptBridgesHdd);
    ui->comboBoxRDiskChannel->setCurrentIndex(selected);
    enableCurrentlySelectedChannel_RDisk();
    restrictRDiskBridges(ui->comboBoxRDiskChannel, ui->comboBoxRDiskBus->currentData().toInt(),
                         ui->comboBoxRDiskType->currentData().toUInt());
}

void
SettingsOtherRemovable::on_comboBoxMOBus_currentIndexChanged(int index)
{
    if (index >= 0) {
        int  bus     = ui->comboBoxMOBus->currentData().toInt();
        bool enabled = (bus != MO_BUS_DISABLED);
        ui->comboBoxMOChannel->setEnabled(enabled);
        ui->comboBoxMOType->setEnabled(enabled);
        Harddrives::populateBusChannels(ui->comboBoxMOChannel->model(), bus, Harddrives::busTrackClass);
    }
}

void
SettingsOtherRemovable::on_comboBoxRDiskBus_currentIndexChanged(int index)
{
    if (index >= 0) {
        int  bus     = ui->comboBoxRDiskBus->currentData().toInt();
        bool enabled = (bus != RDISK_BUS_DISABLED);
        ui->comboBoxRDiskChannel->setEnabled(enabled);
        ui->comboBoxRDiskType->setEnabled(enabled);
        Harddrives::populateBusChannels(ui->comboBoxRDiskChannel->model(), bus, Harddrives::busTrackClass,
                                        Harddrives::LptBridgesHdd);
        restrictRDiskBridges(ui->comboBoxRDiskChannel, bus, ui->comboBoxRDiskType->currentData().toUInt());
    }
    updateRDiskTypeCombo();
}

void
SettingsOtherRemovable::updateRDiskTypeCombo()
{
    int   bus   = ui->comboBoxRDiskBus->currentData().toInt();
    auto *model = qobject_cast<QStandardItemModel *>(ui->comboBoxRDiskType->model());

    for (int i = 0; i < model->rowCount(); i++) {
        auto *item = model->item(i);
        if (item)
            item->setEnabled(rdiskTypeBusCompatible(bus, item->data(Qt::UserRole).toUInt()));
    }
}

void
SettingsOtherRemovable::on_comboBoxMOBus_activated(int)
{
    auto i = ui->treeViewMO->currentDrive();
    if (!i.isValid())
        return;
    const int bus = ui->comboBoxMOBus->currentData().toInt();
    if (bus == i.data(Qt::UserRole).toInt() || !Harddrives::selectFreeChannel(ui->comboBoxMOChannel, bus)) {
        onMORowChanged(i);
        return;
    }
    Harddrives::busTrackClass->device_track(0, DEV_MO, ui->treeViewMO->model()->data(i, Qt::UserRole).toInt(), ui->treeViewMO->model()->data(i, Qt::UserRole + 1).toInt());
    setMOBus(ui->treeViewMO->model(),
             ui->treeViewMO->currentDrive(),
             ui->comboBoxMOBus->currentData().toUInt(),
             ui->comboBoxMOChannel->currentData().toUInt());
    setMOType(ui->treeViewMO->model(),
              ui->treeViewMO->currentDrive(),
              ui->comboBoxMOType->currentData().toUInt());
    ui->treeViewMO->resizeColumnToContents(0);
    Harddrives::busTrackClass->device_track(1, DEV_MO, ui->treeViewMO->model()->data(i, Qt::UserRole).toInt(), ui->treeViewMO->model()->data(i, Qt::UserRole + 1).toInt());
    /* On another bus or channel, the drive may be another controller's. */
    ui->treeViewMO->regroup();
    emit moChannelChanged();
}

void
SettingsOtherRemovable::on_comboBoxRDiskBus_activated(int)
{
    auto i = ui->treeViewRDisk->currentDrive();
    if (!i.isValid())
        return;
    const int bus = ui->comboBoxRDiskBus->currentData().toInt();
    if (bus == i.data(Qt::UserRole).toInt() || !Harddrives::selectFreeChannel(ui->comboBoxRDiskChannel, bus)) {
        onRDiskRowChanged(i);
        return;
    }
    Harddrives::busTrackClass->device_track(0, DEV_RDISK, ui->treeViewRDisk->model()->data(i, Qt::UserRole).toInt(), rdiskTrackChannel(ui->treeViewRDisk->model()->data(i, Qt::UserRole).toInt(), ui->treeViewRDisk->model()->data(i, Qt::UserRole + 1).toInt()));
    /* A drive type that does not belong on the new bus (its drive_type in rdisk.h) is replaced by
       the first one that does.  The type is left alone when the bus is disabled. */
    int      new_bus = ui->comboBoxRDiskBus->currentData().toInt();
    uint32_t type    = ui->comboBoxRDiskType->currentData().toUInt();
    if ((new_bus != RDISK_BUS_DISABLED) && !rdiskTypeBusCompatible(new_bus, type))
        type = firstCompatibleRDiskType(new_bus);
    ui->comboBoxRDiskType->setCurrentIndex(type);
    restrictRDiskBridges(ui->comboBoxRDiskChannel, new_bus, type);
    setRDiskBus(ui->treeViewRDisk->model(),
                ui->treeViewRDisk->currentDrive(),
                ui->comboBoxRDiskBus->currentData().toUInt(),
                ui->comboBoxRDiskType->currentData().toUInt(),
                ui->comboBoxRDiskChannel->currentData().toUInt());
    setRDiskType(ui->treeViewRDisk->model(),
                 ui->treeViewRDisk->currentDrive(),
                 ui->comboBoxRDiskBus->currentData().toUInt(),
                 ui->comboBoxRDiskType->currentData().toUInt());
    ui->treeViewRDisk->resizeColumnToContents(0);
    Harddrives::busTrackClass->device_track(1, DEV_RDISK, ui->treeViewRDisk->model()->data(i, Qt::UserRole).toInt(), rdiskTrackChannel(ui->treeViewRDisk->model()->data(i, Qt::UserRole).toInt(), ui->treeViewRDisk->model()->data(i, Qt::UserRole + 1).toInt()));
    /* On another bus or channel, the drive may be another controller's. */
    ui->treeViewRDisk->regroup();
    emit rdiskChannelChanged();
}

void
SettingsOtherRemovable::enableCurrentlySelectedChannel_MO()
{
    const auto *item_model = qobject_cast<QStandardItemModel *>(ui->comboBoxMOChannel->model());
    const auto  index      = ui->comboBoxMOChannel->currentIndex();
    auto       *item       = item_model->item(index);
    if (item)
        item->setEnabled(true);
}

void
SettingsOtherRemovable::enableCurrentlySelectedChannel_RDisk()
{
    const auto *item_model = qobject_cast<QStandardItemModel *>(ui->comboBoxRDiskChannel->model());
    const auto  index      = ui->comboBoxRDiskChannel->currentIndex();
    auto       *item       = item_model->item(index);
    if (item)
        item->setEnabled(true);

    /* On bus LPT the drive may change its bridge and keep its port. */
    if ((index >= 0) && (ui->comboBoxRDiskBus->currentData().toInt() == RDISK_BUS_LPT)) {
        const int first = index - (index % HDD_LPT_BRIDGES);

        for (int i = first; i < (first + HDD_LPT_BRIDGES); i++) {
            auto *other = item_model->item(i);
            if (other && Harddrives::lptPortEnabled(first / HDD_LPT_BRIDGES))
                other->setEnabled(true);
        }
    }
}
void
SettingsOtherRemovable::on_comboBoxMOChannel_activated(int)
{
    auto i = ui->treeViewMO->currentDrive();
    if (!i.isValid() || (ui->comboBoxMOChannel->currentIndex() < 0))
        return;
    Harddrives::busTrackClass->device_track(0, DEV_MO, ui->treeViewMO->model()->data(i, Qt::UserRole).toInt(), ui->treeViewMO->model()->data(i, Qt::UserRole + 1).toInt());
    setMOBus(ui->treeViewMO->model(),
             ui->treeViewMO->currentDrive(),
             ui->comboBoxMOBus->currentData().toUInt(),
             ui->comboBoxMOChannel->currentData().toUInt());
    Harddrives::busTrackClass->device_track(1, DEV_MO, ui->treeViewMO->model()->data(i, Qt::UserRole).toInt(), ui->treeViewMO->model()->data(i, Qt::UserRole + 1).toInt());
    ui->treeViewMO->resizeColumnToContents(0);
    /* On another bus or channel, the drive may be another controller's. */
    ui->treeViewMO->regroup();
    emit moChannelChanged();
}

void
SettingsOtherRemovable::on_comboBoxRDiskChannel_activated(int)
{
    auto i = ui->treeViewRDisk->currentDrive();
    if (!i.isValid() || (ui->comboBoxRDiskChannel->currentIndex() < 0))
        return;
    Harddrives::busTrackClass->device_track(0, DEV_RDISK, ui->treeViewRDisk->model()->data(i, Qt::UserRole).toInt(), rdiskTrackChannel(ui->treeViewRDisk->model()->data(i, Qt::UserRole).toInt(), ui->treeViewRDisk->model()->data(i, Qt::UserRole + 1).toInt()));
    setRDiskBus(ui->treeViewRDisk->model(),
                ui->treeViewRDisk->currentDrive(),
                ui->comboBoxRDiskBus->currentData().toUInt(),
                ui->comboBoxRDiskType->currentData().toUInt(),
                ui->comboBoxRDiskChannel->currentData().toUInt());
    Harddrives::busTrackClass->device_track(1, DEV_RDISK, ui->treeViewRDisk->model()->data(i, Qt::UserRole).toInt(),
                                            rdiskTrackChannel(ui->treeViewRDisk->model()->data(i, Qt::UserRole).toInt(),
                                                              ui->treeViewRDisk->model()->data(i, Qt::UserRole + 1).toInt()));
    ui->treeViewRDisk->resizeColumnToContents(0);
    /* On another bus or channel, the drive may be another controller's. */
    ui->treeViewRDisk->regroup();
    emit rdiskChannelChanged();
}

void
SettingsOtherRemovable::on_comboBoxMOType_activated(int)
{
    setMOType(ui->treeViewMO->model(),
              ui->treeViewMO->currentDrive(),
              ui->comboBoxMOType->currentData().toUInt());
    ui->treeViewMO->resizeColumnToContents(0);
}

void
SettingsOtherRemovable::on_comboBoxRDiskType_activated(int)
{
    setRDiskType(ui->treeViewRDisk->model(),
                 ui->treeViewRDisk->currentDrive(),
                 ui->comboBoxRDiskBus->currentData().toUInt(),
                 ui->comboBoxRDiskType->currentData().toUInt());
    ui->treeViewRDisk->resizeColumnToContents(1);

    /* On bus LPT the type decides which bridges can be chosen, and how the
       list names the channel. */
    if (ui->comboBoxRDiskBus->currentData().toInt() == RDISK_BUS_LPT) {
        reloadBusChannels_RDisk();
        on_comboBoxRDiskChannel_activated(ui->comboBoxRDiskChannel->currentIndex());
    }
}

void
SettingsOtherRemovable::onTapeRowChanged(const QModelIndex &current)
{
    if (!current.isValid())
        return;
    uint8_t bus     = current.siblingAtColumn(0).data(Qt::UserRole).toUInt();
    uint8_t channel = current.siblingAtColumn(0).data(Qt::UserRole + 1).toUInt();
    uint8_t type    = current.siblingAtColumn(1).data(Qt::UserRole).toUInt();

    ui->comboBoxTapeBus->setCurrentIndex(-1);
    const int busIndex = ui->comboBoxTapeBus->findData(bus);
    if (busIndex >= 0)
        ui->comboBoxTapeBus->setCurrentIndex(busIndex);

    {
        /* A drive whose channel is not listed shows none. */
        const QSignalBlocker channelBlocker(ui->comboBoxTapeChannel);
        ui->comboBoxTapeChannel->setCurrentIndex(ui->comboBoxTapeChannel->findData(channel));
    }
    ui->comboBoxTapeType->setCurrentIndex(type);
    updateTapeTypeCombo();
    enableCurrentlySelectedChannel_Tape();
}

void
SettingsOtherRemovable::reloadBusChannels_Tape()
{
    auto selected = ui->comboBoxTapeChannel->currentIndex();
    Harddrives::populateBusChannels(ui->comboBoxTapeChannel->model(),
                                    ui->comboBoxTapeBus->currentData().toInt(), Harddrives::busTrackClass);
    ui->comboBoxTapeChannel->setCurrentIndex(selected);
    enableCurrentlySelectedChannel_Tape();
}

void
SettingsOtherRemovable::on_comboBoxTapeBus_currentIndexChanged(int index)
{
    if (index >= 0) {
        int  bus     = ui->comboBoxTapeBus->currentData().toInt();
        bool enabled = (bus != TAPE_BUS_DISABLED);
        ui->comboBoxTapeChannel->setEnabled(enabled);
        ui->comboBoxTapeType->setEnabled(enabled);
        Harddrives::populateBusChannels(ui->comboBoxTapeChannel->model(), bus, Harddrives::busTrackClass);
    }
    updateTapeTypeCombo();
}

void
SettingsOtherRemovable::updateTapeTypeCombo()
{
    int  bus = ui->comboBoxTapeBus->currentData().toInt();
    auto *model = qobject_cast<QStandardItemModel *>(ui->comboBoxTapeType->model());

    for (int i = 0; i < model->rowCount(); i++) {
        auto *item = model->item(i);
        if (item)
            item->setEnabled(tapeTypeBusCompatible(bus, item->data(Qt::UserRole).toUInt()));
    }
}


void
SettingsOtherRemovable::on_comboBoxTapeBus_activated(int)
{
    auto i = ui->treeViewTape->currentDrive();
    if (!i.isValid())
        return;
    const int bus = ui->comboBoxTapeBus->currentData().toInt();
    if (bus == i.data(Qt::UserRole).toInt() || !Harddrives::selectFreeChannel(ui->comboBoxTapeChannel, bus)) {
        onTapeRowChanged(i);
        return;
    }
    Harddrives::busTrackClass->device_track(0, DEV_TAPE, ui->treeViewTape->model()->data(i, Qt::UserRole).toInt(), ui->treeViewTape->model()->data(i, Qt::UserRole + 1).toInt());
    uint32_t type = ui->comboBoxTapeType->currentData().toUInt();
    if (!tapeTypeBusCompatible(ui->comboBoxTapeBus->currentData().toInt(), type))
        type = firstCompatibleTapeType(ui->comboBoxTapeBus->currentData().toInt());
    ui->comboBoxTapeType->setCurrentIndex(type);

    setTapeBus(ui->treeViewTape->model(),
               ui->treeViewTape->currentDrive(),
               ui->comboBoxTapeBus->currentData().toUInt(),
               ui->comboBoxTapeChannel->currentData().toUInt());
    setTapeType(ui->treeViewTape->model(),
                ui->treeViewTape->currentDrive(),
                ui->comboBoxTapeType->currentData().toUInt());
    ui->treeViewTape->resizeColumnToContents(0);
    Harddrives::busTrackClass->device_track(1, DEV_TAPE, ui->treeViewTape->model()->data(i, Qt::UserRole).toInt(), ui->treeViewTape->model()->data(i, Qt::UserRole + 1).toInt());
    /* On another bus or channel, the drive may be another controller's. */
    ui->treeViewTape->regroup();
    emit tapeChannelChanged();
}

void
SettingsOtherRemovable::enableCurrentlySelectedChannel_Tape()
{
    const auto *item_model = qobject_cast<QStandardItemModel *>(ui->comboBoxTapeChannel->model());
    const auto  index      = ui->comboBoxTapeChannel->currentIndex();
    auto       *item       = item_model->item(index);
    if (item)
        item->setEnabled(true);
}

void
SettingsOtherRemovable::on_comboBoxTapeChannel_activated(int)
{
    auto i = ui->treeViewTape->currentDrive();
    if (!i.isValid() || (ui->comboBoxTapeChannel->currentIndex() < 0))
        return;
    Harddrives::busTrackClass->device_track(0, DEV_TAPE, ui->treeViewTape->model()->data(i, Qt::UserRole).toInt(), ui->treeViewTape->model()->data(i, Qt::UserRole + 1).toInt());
    setTapeBus(ui->treeViewTape->model(),
               ui->treeViewTape->currentDrive(),
               ui->comboBoxTapeBus->currentData().toUInt(),
               ui->comboBoxTapeChannel->currentData().toUInt());
    Harddrives::busTrackClass->device_track(1, DEV_TAPE, ui->treeViewTape->model()->data(i, Qt::UserRole).toInt(), ui->treeViewTape->model()->data(i, Qt::UserRole + 1).toInt());
    ui->treeViewTape->resizeColumnToContents(0);
    /* On another bus or channel, the drive may be another controller's. */
    ui->treeViewTape->regroup();
    emit tapeChannelChanged();
}

void
SettingsOtherRemovable::on_comboBoxTapeType_activated(int)
{
    setTapeType(ui->treeViewTape->model(),
                ui->treeViewTape->currentDrive(),
                ui->comboBoxTapeType->currentData().toUInt());
    ui->treeViewTape->resizeColumnToContents(1);
}

void
SettingsOtherRemovable::onMDRowChanged(const QModelIndex &current)
{
    if (!current.isValid())
        return;
    uint8_t bus     = current.siblingAtColumn(0).data(Qt::UserRole).toUInt();
    uint8_t channel = current.siblingAtColumn(0).data(Qt::UserRole + 1).toUInt();
    uint8_t type    = current.siblingAtColumn(1).data(Qt::UserRole).toUInt();

    ui->comboBoxMDBus->setCurrentIndex(-1);
    const int busIndex = ui->comboBoxMDBus->findData(bus);
    if (busIndex >= 0)
        ui->comboBoxMDBus->setCurrentIndex(busIndex);

    {
        /* A drive whose channel is not listed shows none. */
        const QSignalBlocker channelBlocker(ui->comboBoxMDChannel);
        ui->comboBoxMDChannel->setCurrentIndex(ui->comboBoxMDChannel->findData(channel));
    }
    ui->comboBoxMDType->setCurrentIndex(type);
    enableCurrentlySelectedChannel_MD();
}

void
SettingsOtherRemovable::reloadBusChannels_MD()
{
    auto selected = ui->comboBoxMDChannel->currentIndex();
    Harddrives::populateBusChannels(ui->comboBoxMDChannel->model(),
                                    ui->comboBoxMDBus->currentData().toInt(), Harddrives::busTrackClass);
    ui->comboBoxMDChannel->setCurrentIndex(selected);
    enableCurrentlySelectedChannel_MD();
}

void
SettingsOtherRemovable::on_comboBoxMDBus_currentIndexChanged(int index)
{
    if (index >= 0) {
        int  bus     = ui->comboBoxMDBus->currentData().toInt();
        bool enabled = (bus != MD_BUS_DISABLED);
        ui->comboBoxMDChannel->setEnabled(enabled);
        ui->comboBoxMDType->setEnabled(enabled);
        Harddrives::populateBusChannels(ui->comboBoxMDChannel->model(), bus, Harddrives::busTrackClass);
    }
}

void
SettingsOtherRemovable::on_comboBoxMDBus_activated(int)
{
    auto i = ui->treeViewMD->currentDrive();
    if (!i.isValid())
        return;
    const int bus = ui->comboBoxMDBus->currentData().toInt();
    if (bus == i.data(Qt::UserRole).toInt() || !Harddrives::selectFreeChannel(ui->comboBoxMDChannel, bus)) {
        onMDRowChanged(i);
        return;
    }
    Harddrives::busTrackClass->device_track(0, DEV_MD, ui->treeViewMD->model()->data(i, Qt::UserRole).toInt(), ui->treeViewMD->model()->data(i, Qt::UserRole + 1).toInt());
    setMDBus(ui->treeViewMD->model(),
             ui->treeViewMD->currentDrive(),
             ui->comboBoxMDBus->currentData().toUInt(),
             ui->comboBoxMDChannel->currentData().toUInt());
    setMDType(ui->treeViewMD->model(),
              ui->treeViewMD->currentDrive(),
              ui->comboBoxMDType->currentData().toUInt());
    ui->treeViewMD->resizeColumnToContents(0);
    Harddrives::busTrackClass->device_track(1, DEV_MD, ui->treeViewMD->model()->data(i, Qt::UserRole).toInt(), ui->treeViewMD->model()->data(i, Qt::UserRole + 1).toInt());
    /* On another bus or channel, the drive may be another controller's. */
    ui->treeViewMD->regroup();
    emit mdChannelChanged();
}

void
SettingsOtherRemovable::on_comboBoxMDChannel_activated(int)
{
    auto i = ui->treeViewMD->currentDrive();
    if (!i.isValid() || (ui->comboBoxMDChannel->currentIndex() < 0))
        return;
    Harddrives::busTrackClass->device_track(0, DEV_MD, ui->treeViewMD->model()->data(i, Qt::UserRole).toInt(), ui->treeViewMD->model()->data(i, Qt::UserRole + 1).toInt());
    setMDBus(ui->treeViewMD->model(),
             ui->treeViewMD->currentDrive(),
             ui->comboBoxMDBus->currentData().toUInt(),
             ui->comboBoxMDChannel->currentData().toUInt());
    Harddrives::busTrackClass->device_track(1, DEV_MD, ui->treeViewMD->model()->data(i, Qt::UserRole).toInt(), ui->treeViewMD->model()->data(i, Qt::UserRole + 1).toInt());
    ui->treeViewMD->resizeColumnToContents(0);
    /* On another bus or channel, the drive may be another controller's. */
    ui->treeViewMD->regroup();
    emit mdChannelChanged();
}

void
SettingsOtherRemovable::on_comboBoxMDType_activated(int)
{
    setMDType(ui->treeViewMD->model(),
              ui->treeViewMD->currentDrive(),
              ui->comboBoxMDType->currentData().toUInt());
    ui->treeViewMD->resizeColumnToContents(0);
}

void
SettingsOtherRemovable::enableCurrentlySelectedChannel_MD()
{
    const auto *item_model = qobject_cast<QStandardItemModel *>(ui->comboBoxMDChannel->model());
    const auto  index      = ui->comboBoxMDChannel->currentIndex();
    auto       *item       = item_model->item(index);
    if (item)
        item->setEnabled(true);
}
