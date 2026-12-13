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
#include <QSignalBlocker>
#include <QFormLayout>
#include <QLabel>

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
#include "qt_settings_bus_tracking.hpp"
#include "qt_preferences.hpp"
#include "qt_defs.hpp"

uint64_t               ifa[FDD_NUM] = { 0 };
int                    inc[CDROM_NUM] = { 0 };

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

    model->setData(idx, QObject::tr(fdd_getname(type)));
    model->setData(idx, type, Qt::UserRole);
    model->setData(idx, icon, Qt::DecorationRole);
}

/* On bus LPT the list's channel is the port and, above it, the bridge. */
static QString
cdromChannelName(uint8_t bus, uint8_t channel)
{
    if (bus == CDROM_BUS_LPT)
        return Harddrives::lptChannelName(channel);

    return Harddrives::BusChannelName(bus, channel);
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
            else if (cdrom_is_cdrw(type))
                icon = cdrw_icon;
            else if (cdrom_is_cdr(type))
                icon = cdr_icon;
            else
                icon = cdrom_icon;
            break;
    }

    auto i = idx.siblingAtColumn(0);
    model->setData(i, cdromChannelName(bus, channel));
    model->setData(i, bus, Qt::UserRole);
    model->setData(i, channel, Qt::UserRole + 1);
    model->setData(i, icon, Qt::DecorationRole);
}

static void
setCDROMSpeed(QAbstractItemModel *model, const QModelIndex &idx, uint8_t speed)
{
    if (!speed)
        speed = 8;
    auto i = idx.siblingAtColumn(1);
    if (speed > 72)
        model->setData(i, QObject::tr("Turbo"));
    else
        model->setData(i, QString("%1x").arg(speed));
    model->setData(i, speed, Qt::UserRole);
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
    int hd   = cdrom_get_hd_speed(type);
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

    if (hd > 0 && hd != -1) {
        if (cdrom_drive_types[type].hd_type == 1)
            parts << QString("%1x HD").arg(hd);
        else
            parts << QString("%1x BD").arg(hd);
    } else if (hd == -1) {
        if ((cdrom_drive_types[type].hd_type == 1) || (QString(cdrom_drive_types[type].internal_name) == "86ultra"))
            parts << QString("HD");

        if (cdrom_drive_types[type].hd_type == 0)
            parts << QString("BD");
    }
    if (!parts.isEmpty())
        name += " (" + parts.join("/") + ")";
    return name;
}

static bool
cdromTypeFits(int bus, int type)
{
    const int supported = cdrom_drive_types[type].bus_type;
    if (bus == CDROM_BUS_MITSUMI || bus == CDROM_BUS_DISABLED)
        return false;
    if (bus == CDROM_BUS_LPT)
        bus = CDROM_BUS_ATAPI;
    return supported == bus || (supported == BUS_TYPE_BOTH && (bus == CDROM_BUS_ATAPI || bus == CDROM_BUS_SCSI));
}

static void
setCDROMType(QAbstractItemModel *model, const QModelIndex &idx, int type)
{
    auto i = idx.siblingAtColumn(2);
    if (idx.siblingAtColumn(0).data(Qt::UserRole).toUInt() == CDROM_BUS_DISABLED)
        model->setData(i, QCoreApplication::translate("", "None"));
    else if (idx.siblingAtColumn(0).data(Qt::UserRole).toUInt() == CDROM_BUS_MITSUMI)
        model->setData(i, "Mitsumi");
    else
        model->setData(i, CDROMName(type));
    model->setData(i, type, Qt::UserRole);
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

    model = new QStandardItemModel(0, 3, this);
    ui->treeViewFloppy->setModel(model);
    model->setHeaderData(0, Qt::Horizontal, tr("Type"));
    model->setHeaderData(1, Qt::Horizontal, tr("Turbo"));
    model->setHeaderData(2, Qt::Horizontal, tr("Check BPB"));

    model->insertRows(0, FDD_NUM);
    /* Floppy drives category */
    for (int i = 0; i < FDD_NUM; i++) {
        auto idx  = model->index(i, 0);
        int  type = fdd_get_type(&drives[i]);
        setFloppyType(model, idx, type);
        model->setData(idx.siblingAtColumn(1), fdd_get_turbo(&drives[i]) > 0 ? tr("On") : tr("Off"));
        model->setData(idx.siblingAtColumn(2), fdd_get_check_bpb(&drives[i]) > 0 ? tr("On") : tr("Off"));

#ifndef DISABLE_FDD_AUDIO
        ifa[i] = fdd_get_audio_profile(&drives[i]);
#else
        ifa[i] = 0;
#endif
        Harddrives::busTrackClass->device_track(fdd_get_type(&drives[i]) ? 1 : 0, DEV_FDD, TAPE_BUS_FDC, i);
    }

    for (int i = 0; i < model->columnCount(); i++)
        ui->treeViewFloppy->resizeColumnToContents(i);

    connect(ui->treeViewFloppy->selectionModel(), &QItemSelectionModel::currentRowChanged,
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

    floppyList = new Harddrives::DriveList(ui->treeViewFloppy, ui->floppyControls, tr("New floppy drive"),
        DEV_FDD, nullptr, [this](QComboBox &types, int) {
        auto *source = ui->comboBoxFloppyType;
        for (int i = 0; i < source->count(); ++i)
            types.addItem(source->itemText(i), source->itemData(i));
        const int standard = types.findData(fdd_get_from_internal_name((char *) "35_2hd"));
        if (standard >= 0)
            types.setCurrentIndex(standard);
    }, [this](const QModelIndex &idx, int, int, int type) {
        setFloppyType(ui->treeViewFloppy->model(), idx, type);
        ifa[idx.row()] = 0;
    });
    floppyList->snapshot = [](int row) { return [row, value = ifa[row]] { ifa[row] = value; }; };
    floppyList->changed = [this] { emit floppyChannelChanged(); };

    cdrom_disabled_icon = QIcon(":/settings/qt/icons/cdrom_disabled.ico");
    cdrom_icon          = QIcon(":/settings/qt/icons/cdrom.ico");
    cdr_icon            = QIcon(":/settings/qt/icons/cdr.ico");
    cdrw_icon           = QIcon(":/settings/qt/icons/cdrw.ico");
    dvdrom_icon         = QIcon(":/settings/qt/icons/dvdrom.ico");
    dvdram_icon         = QIcon(":/settings/qt/icons/dvdram.ico");
    hd_dvdrom_icon      = QIcon(":/settings/qt/icons/hd_dvdrom.ico");
    bdrom_icon          = QIcon(":/settings/qt/icons/bdrom.ico");

    Harddrives::populateCDROMBuses(ui->comboBoxBus->model());

    model = new QStandardItemModel(0, 3, this);
    ui->treeViewCDROM->setModel(model);
    model->setHeaderData(0, Qt::Horizontal, tr("Channel"));
    model->setHeaderData(1, Qt::Horizontal, tr("Speed"));
    model->setHeaderData(2, Qt::Horizontal, tr("Type"));
    model->insertRows(0, CDROM_NUM);
    for (int i = 0; i < CDROM_NUM; i++) {
        auto idx  = model->index(i, 0);
        int  type = cdrom_get_type(i);
        setCDROMBus(model, idx, cdrom[i].bus_type, type, cdromListChannel(&cdrom[i]));
        setCDROMType(model, idx.siblingAtColumn(2), type);
        int speed = cdrom_get_speed(type);
        if (speed == -1)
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
        inc[i] = cdrom[i].no_check;
    }
    for (int i = 0; i < model->columnCount(); i++)
        ui->treeViewCDROM->resizeColumnToContents(i);

    connect(ui->treeViewCDROM->selectionModel(), &QItemSelectionModel::currentRowChanged,
            this, &SettingsFloppyCDROM::onCDROMRowChanged);
    connect(ui->checkBoxUnlimitedCapacity, &QCheckBox::clicked, this, [this](bool unlimited) {
        const auto idx = ui->treeViewCDROM->currentIndex();
        if (idx.isValid())
            ui->treeViewCDROM->model()->setData(idx.siblingAtColumn(1), !unlimited, Qt::UserRole + 4);
    });
    connect(ui->checkBoxErrorCheck, &QCheckBox::clicked, this, [this](bool checked) {
        const auto idx = ui->treeViewCDROM->currentIndex();
        if (idx.isValid())
            inc[idx.row()] = !checked;
    });
    auto *optical = new Harddrives::DriveList(ui->treeViewCDROM, ui->cdControls, tr("New CD-ROM drive"),
        DEV_CDROM, ui->comboBoxBus, [](QComboBox &types, int bus) {
        if (bus == CDROM_BUS_MITSUMI)
            types.addItem("Mitsumi", 0);
        for (int i = 0; cdrom_drive_types[i].bus_type != BUS_TYPE_NONE; ++i)
            if (cdromTypeFits(bus, i))
                types.addItem(CDROMName(i), i);
    }, [this](const QModelIndex &idx, int bus, int channel, int type) {
        auto *model = ui->treeViewCDROM->model();
        setCDROMBus(model, idx, bus, type, channel);
        setCDROMType(model, idx, type);
        const int speed = bus == CDROM_BUS_MITSUMI ? 2 : cdrom_get_speed(type);
        setCDROMSpeed(model, idx, speed > 0 ? speed : 8);
        model->setData(idx.siblingAtColumn(1), qMax(1, (int) cdrom_get_dvd_speed(type)), Qt::UserRole + 2);
        model->setData(idx.siblingAtColumn(1), qMax(1, (int) cdrom_get_hd_speed(type)), Qt::UserRole + 3);
    });
    optical->snapshot = [](int row) { return [row, value = inc[row]] { inc[row] = value; }; };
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
        const bool noDrives = layout == FloppyLayout::NoDrives;
        const bool wasConfigurable = floppyLayout == FloppyLayout::Configurable;
        const bool hadNoDrives = floppyLayout == FloppyLayout::NoDrives;
        auto *view = ui->treeViewFloppy;
        auto *model = view->model();
        const QSignalBlocker selectionSignals(view->selectionModel());
        if (wasConfigurable)
            pendingFloppies.resize(FDD_NUM);

        const int fixedType = fdd_get_from_internal_name((char *) "35_2dd");
        for (int i = 0; i < FDD_NUM; ++i) {
            const auto idx = model->index(i, 0);
            const auto turbo = idx.siblingAtColumn(1);
            const int oldType = idx.data(Qt::UserRole).toInt();
            auto &pending = pendingFloppies[i];
            if (wasConfigurable)
                pending = { oldType, turbo.data() == tr("On"), ifa[i] };
            else if (noDrives && oldType == pending.type)
                pending.audioProfile = ifa[i];

            int type = 0;
            if (configurable)
                type = pending.type;
            else if (!noDrives && i < 2)
                type = fixedType;

            if (noDrives)
                ifa[i] = 0;
            else if (hadNoDrives || type != oldType)
                ifa[i] = type == pending.type ? pending.audioProfile : 0;
            setFloppyType(model, idx, type);
            model->setData(turbo, configurable && pending.turbo ? tr("On") : tr("Off"));
            Harddrives::busTrackClass->device_track(type != 0, DEV_FDD, TAPE_BUS_FDC, i);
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
    }
    if (layout != FloppyLayout::NoDrives)
        onFloppyRowChanged(ui->treeViewFloppy->currentIndex());
}

int
SettingsFloppyCDROM::changed()
{
    int has_changed  = 0;
    int soft_changed = 0;

    auto *model = ui->treeViewFloppy->model();
    for (int i = 0; i < FDD_NUM; i++) {
        has_changed  |= (fdd_get_type(&drives[i])          != model->index(i, 0).data(Qt::UserRole).toInt());
        has_changed  |= (fdd_get_turbo(&drives[i])         != (model->index(i, 1).data() == tr("On") ? 1 : 0));
        has_changed  |= (fdd_get_check_bpb(&drives[i])     != (model->index(i, 2).data() == tr("On") ? 1 : 0));
#ifndef DISABLE_FDD_AUDIO
        has_changed  |= (fdd_get_audio_profile(&drives[i]) != (int) (uint32_t) ifa[i]);
#endif
    }

    /* Removable devices category */
    model = ui->treeViewCDROM->model();
    for (int i = 0; i < CDROM_NUM; i++) {
        has_changed  |= (cdrom[i].bus_type        != model->index(i, 0).data(Qt::UserRole).toUInt());
        has_changed  |= (cdromListChannel(&cdrom[i]) != model->index(i, 0).data(Qt::UserRole + 1).toUInt());
        has_changed  |= cdrom[i].speed && (cdrom[i].speed != model->index(i, 1).data(Qt::UserRole).toUInt());
        has_changed  |= (cdrom[i].dvd_speed != model->index(i, 1).data(Qt::UserRole + 2).toUInt());
        has_changed  |= (cdrom[i].hd_speed != model->index(i, 1).data(Qt::UserRole + 3).toUInt());
        has_changed  |= (cdrom_get_type(i)        != model->index(i, 2).data(Qt::UserRole).toInt());
        has_changed  |= (cdrom[i].restricted_capacity != model->index(i, 1).data(Qt::UserRole + 4).toUInt());
        soft_changed |= (cdrom[i].no_check        != inc[i]);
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

    auto *model = ui->treeViewFloppy->model();
    for (int i = 0; i < FDD_NUM; i++) {
        fdd_set_type(&drives[i], model->index(i, 0).data(Qt::UserRole).toInt());
        fdd_set_turbo(&drives[i], model->index(i, 1).data() == tr("On") ? 1 : 0);
        fdd_set_check_bpb(&drives[i], model->index(i, 2).data() == tr("On") ? 1 : 0);
#ifndef DISABLE_FDD_AUDIO
        fdd_set_audio_profile(&drives[i], ifa[i]);
#endif
    }

    /* Removable devices category */
    model = ui->treeViewCDROM->model();
    for (int i = 0; i < CDROM_NUM; i++) {
        cdrom[i].priv        = NULL;
        cdrom[i].ops         = NULL;
        cdrom[i].local       = NULL;
        cdrom[i].insert      = NULL;
        cdrom[i].close       = NULL;
        cdrom[i].get_volume  = NULL;
        cdrom[i].get_channel = NULL;
        cdrom[i].bus_type    = model->index(i, 0).data(Qt::UserRole).toUInt();
        cdrom[i].res         = model->index(i, 0).data(Qt::UserRole + 1).toUInt();
        if (cdrom[i].bus_type == CDROM_BUS_LPT) {
            cdrom[i].lpt_bridge = cdrom[i].res >> 2;
            cdrom[i].res &= 3;
        } else
            cdrom[i].lpt_bridge = HDD_LPT_BPCK;
        cdrom[i].speed       = model->index(i, 1).data(Qt::UserRole).toUInt();
        cdrom[i].dvd_speed   = model->index(i, 1).data(Qt::UserRole + 2).toUInt();
        cdrom[i].hd_speed    = model->index(i, 1).data(Qt::UserRole + 3).toUInt();
        cdrom[i].no_check    = inc[i];
        cdrom[i].restricted_capacity = model->index(i, 1).data(Qt::UserRole + 4).toUInt();
        cdrom_set_type(i, model->index(i, 2).data(Qt::UserRole).toInt());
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

    int type = current.siblingAtColumn(0).data(Qt::UserRole).toInt();
    ui->comboBoxFloppyType->setCurrentIndex(ui->comboBoxFloppyType->findData(type));
    ui->checkBoxTurboTimings->setChecked(current.siblingAtColumn(1).data() == tr("On"));
    ui->checkBoxCheckBPB->setChecked(current.siblingAtColumn(2).data() == tr("On"));

    int prof = ifa[current.row()];

#ifndef DISABLE_FDD_AUDIO
    // Rebuild audio profile combo box based on drive type
    ui->comboBoxFloppyAudio->clear();

    int profile_count = fdd_audio_get_profile_count();
    if ((!profile_count) || (type == 0)) {
        ui->comboBoxFloppyAudio->addItem(tr("None"), 0);
        ui->comboBoxFloppyAudio->setCurrentIndex(0);
        ui->comboBoxFloppyAudio->setEnabled(false);

        // Update the model to reflect "None" profile
        ifa[current.row()] = 0;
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
        ifa[current.row()] = 0;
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
    uint32_t type    = current.siblingAtColumn(2).data(Qt::UserRole).toUInt();

    ui->comboBoxBus->setCurrentIndex(-1);
    const int busIndex = ui->comboBoxBus->findData(bus);
    if (busIndex >= 0)
        ui->comboBoxBus->setCurrentIndex(busIndex);

    const int channelIndex = ui->comboBoxChannel->findData(channel);
    if (channelIndex >= 0)
        ui->comboBoxChannel->setCurrentIndex(channelIndex);

    const QSignalBlocker populating(ui->comboBoxCDROMType);
    auto *modelType  = ui->comboBoxCDROMType->model();
    int   removeRows = modelType->rowCount();

    uint32_t j               = 0;
    int      selectedTypeRow = 0;
    int      eligibleRows    = 0;
    scCDROMType->removeRows();
    Models::Batch typeRows(modelType);
    while (cdrom_drive_types[j].bus_type != BUS_TYPE_NONE) {
        if (cdromTypeFits(bus, j)) {
            QString name = CDROMName(j);
            typeRows.add(name, j);
            scCDROMType->addDevice(nullptr, name);
            if (type == j)
                selectedTypeRow = eligibleRows;
            ++eligibleRows;
        }
        ++j;
    }
    typeRows.commit();
    modelType->removeRows(0, removeRows);
    ui->comboBoxCDROMType->setEnabled(eligibleRows > 1);
    ui->comboBoxCDROMType->setCurrentIndex(-1);
    ui->comboBoxCDROMType->setCurrentIndex(selectedTypeRow);
    ui->comboBoxCDROMType->setToolTip(ui->comboBoxCDROMType->currentText());
    refreshOpticalSpeeds();


    enableCurrentlySelectedChannel();
}

void
SettingsFloppyCDROM::on_checkBoxTurboTimings_stateChanged(int arg1)
{
    auto idx = ui->treeViewFloppy->selectionModel()->currentIndex();
    ui->treeViewFloppy->model()->setData(idx.siblingAtColumn(1), arg1 == Qt::Checked ? tr("On") : tr("Off"));
}

void
SettingsFloppyCDROM::on_checkBoxCheckBPB_stateChanged(int arg1)
{
    auto idx = ui->treeViewFloppy->selectionModel()->currentIndex();
    ui->treeViewFloppy->model()->setData(idx.siblingAtColumn(2), arg1 == Qt::Checked ? tr("On") : tr("Off"));
}

void
SettingsFloppyCDROM::on_comboBoxFloppyType_activated(int index)
{
    auto currentIndex = ui->treeViewFloppy->selectionModel()->currentIndex();
    auto typeIndex    = currentIndex.siblingAtColumn(0);
    index = ui->comboBoxFloppyType->itemData(index).toInt();
    if (!currentIndex.isValid() || !index)
        return;
    Harddrives::busTrackClass->device_track(0, DEV_FDD, TAPE_BUS_FDC, currentIndex.row());
    setFloppyType(ui->treeViewFloppy->model(), typeIndex, index);
    Harddrives::busTrackClass->device_track(index ? 1 : 0, DEV_FDD, TAPE_BUS_FDC, currentIndex.row());
    ui->treeViewFloppy->resizeColumnToContents(0);

    // Trigger row changed to rebuild audio profile list
    onFloppyRowChanged(currentIndex);
}

void
SettingsFloppyCDROM::on_comboBoxFloppyAudio_activated(int)
{
#ifndef DISABLE_FDD_AUDIO
    const auto idx = ui->treeViewFloppy->currentIndex();
    if (idx.isValid())
        ifa[idx.row()] = ui->comboBoxFloppyAudio->currentData().toInt();
#endif
}

/* The machine, disk controllers and sound cards chosen on other pages
   decide who has each IDE channel: bring the names up to date. */
void
SettingsFloppyCDROM::showEvent(QShowEvent *event)
{
    /* As Harddrives::refreshBusNames(), with the bridge of a drive on LPT. */
    auto *model = ui->treeViewCDROM->model();
    for (int row = 0; row < model->rowCount(); row++) {
        const auto idx = model->index(row, 0);

        model->setData(idx, cdromChannelName(idx.data(Qt::UserRole).toUInt(), idx.data(Qt::UserRole + 1).toUInt()));
    }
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
        ui->comboBoxCDROMType->setEnabled((bus == CDROM_BUS_MITSUMI) ? 0 : enabled);

        Harddrives::populateBusChannels(ui->comboBoxChannel->model(), bus, Harddrives::busTrackClass, Harddrives::LptBridgesCdrom);
    }
}

void
SettingsFloppyCDROM::on_comboBoxBus_activated(int)
{
    const auto idx = ui->treeViewCDROM->currentIndex().siblingAtColumn(0);
    const int bus = ui->comboBoxBus->currentData().toInt();
    const int oldBus = idx.data(Qt::UserRole).toInt();
    if (bus == oldBus || !Harddrives::selectFreeChannel(ui->comboBoxChannel, bus)) {
        onCDROMRowChanged(idx);
        return;
    }
    int type = idx.siblingAtColumn(2).data(Qt::UserRole).toInt();
    if (!cdromTypeFits(bus, type)) {
        type = 0;
        if (bus != CDROM_BUS_MITSUMI) {
            while (cdrom_drive_types[type].bus_type != BUS_TYPE_NONE && !cdromTypeFits(bus, type))
                ++type;
            if (cdrom_drive_types[type].bus_type == BUS_TYPE_NONE) {
                onCDROMRowChanged(idx);
                return;
            }
        }
    }
    const int channel = ui->comboBoxChannel->currentData().toInt();
    Harddrives::busTrackClass->device_track(0, DEV_CDROM, oldBus, cdromTrackChannel(oldBus, idx.data(Qt::UserRole + 1).toInt()));
    Harddrives::busTrackClass->device_track(1, DEV_CDROM, bus, cdromTrackChannel(bus, channel));
    auto *model = ui->treeViewCDROM->model();
    setCDROMBus(model, idx, bus, type, channel);
    setCDROMType(model, idx, type);
    const int speed = bus == CDROM_BUS_MITSUMI ? 2 : cdrom_get_speed(type);
    if (speed > 0)
        setCDROMSpeed(model, idx, speed);
    onCDROMRowChanged(idx);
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
    int type = ui->comboBoxCDROMType->currentData().toUInt();
    auto i = ui->treeViewCDROM->selectionModel()->currentIndex().siblingAtColumn(0);
    Harddrives::busTrackClass->device_track(0, DEV_CDROM, ui->treeViewCDROM->model()->data(i, Qt::UserRole).toInt(), cdromTrackChannel(ui->treeViewCDROM->model()->data(i, Qt::UserRole).toInt(), ui->treeViewCDROM->model()->data(i, Qt::UserRole + 1).toInt()));
    setCDROMBus(ui->treeViewCDROM->model(),
                ui->treeViewCDROM->selectionModel()->currentIndex(),
                ui->comboBoxBus->currentData().toUInt(), type,
                ui->comboBoxChannel->currentData().toUInt());
    ui->treeViewCDROM->resizeColumnToContents(0);
    Harddrives::busTrackClass->device_track(1, DEV_CDROM, ui->treeViewCDROM->model()->data(i, Qt::UserRole).toInt(), cdromTrackChannel(ui->treeViewCDROM->model()->data(i, Qt::UserRole).toInt(), ui->treeViewCDROM->model()->data(i, Qt::UserRole + 1).toInt()));
    emit cdromChannelChanged();
}

void
SettingsFloppyCDROM::changeCDROMType(int index)
{
    if (index < 0 || !ui->treeViewCDROM->currentIndex().isValid())
        return;
    const int type = ui->comboBoxCDROMType->currentData().toInt();
    auto *model = ui->treeViewCDROM->model();
    const auto idx = ui->treeViewCDROM->currentIndex().siblingAtColumn(0);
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
    const auto idx = ui->treeViewCDROM->currentIndex().siblingAtColumn(0);
    if (!idx.isValid())
        return;

    const auto speeds = idx.siblingAtColumn(1);
    const int type = idx.siblingAtColumn(2).data(Qt::UserRole).toInt();
    const bool mitsumi = idx.data(Qt::UserRole).toInt() == CDROM_BUS_MITSUMI;
    ui->checkBoxUnlimitedCapacity->setChecked(!speeds.data(Qt::UserRole + 4).toBool());
    ui->checkBoxErrorCheck->setChecked(!inc[idx.row()]);
    auto *form = ui->opticalSpeeds;
    while (form->rowCount())
        form->removeRow(0);
    auto speedField = [&](const QString &label, int fixed, int role, int max) {
        if (fixed == 0)
            return;
        if (fixed > 0) {
            form->addRow(label, new QLabel(tr("%1x").arg(fixed), ui->cdControls));
            return;
        }
        auto *box = new QComboBox(ui->cdControls);
        for (int i = 1; i <= max; ++i)
            box->addItem(tr("%1x").arg(i), i);
        box->addItem(tr("Turbo"), max + 1);
        box->setCurrentIndex(qBound(1, speeds.data(role).toInt(), max + 1) - 1);
        connect(box, qOverload<int>(&QComboBox::activated), this, [this, box, role, speeds](int) {
            auto *model = ui->treeViewCDROM->model();
            if (role == Qt::UserRole)
                setCDROMSpeed(model, speeds, box->currentData().toInt());
            else
                model->setData(speeds, box->currentData(), role);
        });
        form->addRow(label, box);
    };
    speedField(tr("CD speed:"), mitsumi ? 2 : cdrom_get_speed(type), Qt::UserRole, 72);
    speedField(tr("DVD speed:"), mitsumi ? 0 : cdrom_get_dvd_speed(type), Qt::UserRole + 2, 16);
    speedField(tr("HD/BD speed:"), mitsumi ? 0 : cdrom_get_hd_speed(type), Qt::UserRole + 3, 2);
}
