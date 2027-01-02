/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Hard disk configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *
 *          Copyright 2021-2022 Cacodemon345
 *          Copyright 2021 Joakim L. Gilje
 */
#include <algorithm>
#include <cstdint>
#include <cstdio>

extern "C" {
#include <86box/86box.h>
#include <86box/hdd.h>
#include <86box/hdd_audio.h>
#include <86box/qcow2.h>
}

#include <cstring>

#include <QStandardItemModel>
#include <QSignalBlocker>
#include <QFont>
#include <QHash>
#include <QHeaderView>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QDir>
#include <QFile>
#include <QtEndian>

#include "qt_settings_completer.hpp"

#include "qt_harddiskdialog.hpp"

#include "qt_settingsharddisks.hpp"
#include <QStringBuilder>
#include <QGridLayout>
#include <QCheckBox>
#include "ui_qt_settingsharddisks.h"

#include "qt_drive_catalog.hpp"
#include "qt_harddrive_common.hpp"
#include "qt_drive_list.hpp"
#include "qt_drivetreeview.hpp"
#include "qt_settings_bus_tracking.hpp"
#include "qt_preferences.hpp"
#include "qt_defs.hpp"
#include "qt_util.hpp"

const int ColumnBus       = 0;
const int ColumnFilename  = 1;
const int ColumnGeometry  = 2;
const int ColumnSize      = 3;

const int DataBus                = DriveTreeView::DataBus;
const int DataBusChannel         = DriveTreeView::DataChannel;
const int DataBusPrevious        = Qt::UserRole + 2;
const int DataBusChannelPrevious = Qt::UserRole + 3;
const int DataCustomVendor        = Qt::UserRole + 4; /* ColumnBus */
const int DataCustomModel         = Qt::UserRole + 5; /* ColumnBus */
const int DataCustomVersion       = Qt::UserRole + 6; /* ColumnBus */
const int DataSafeWrites          = Qt::UserRole + 7; /* ColumnBus */
const int DataQcow2DataFile       = Qt::UserRole + 8; /* ColumnFilename */
const int DataParent              = Qt::UserRole + 9; /* ColumnFilename */
/**
 * @name Drive data on ColumnBus
 * The image geometry and the rest kept with the drive.
 * @{
 */
const int DataTracks              = Qt::UserRole + 10;
const int DataHeads               = Qt::UserRole + 11;
const int DataSectors             = Qt::UserRole + 12;
const int DataAudio               = Qt::UserRole + 13;
const int DataBlockSize           = Qt::UserRole + 14;
/** @brief The speed preset, an index in hdd_speed_presets[]. */
const int DataSpeedPreset         = Qt::UserRole + 15;
/** @} */
/** @brief The image's format as the tooltip names it, read when the row is added; on ColumnFilename. */
const int DataImageFormat         = Qt::UserRole + 16;
const int DataCreate86D        = Qt::UserRole + 17; /* ColumnBus */
/** @brief The drive's index in hdd[]; a new drive takes the lowest free one. */
const int DataSlot                = DriveTreeView::DataSlot;

QIcon hard_disk_icon;

static bool
genericHDD(uint32_t bus, uint32_t speed)
{
    return (bus == HDD_BUS_IDE || bus == HDD_BUS_ATAPI || bus == HDD_BUS_SCSI || bus == HDD_BUS_LPT) &&
           hdd_preset_is_generic(speed);
}

#if 0
static void
normalize_hd_list()
{
    hard_disk_t ihdd[HDD_NUM];
    int j = 0;

    memset(ihdd, 0x00, HDD_NUM * sizeof(hard_disk_t));

    for (uint8_t i = 0; i < HDD_NUM; i++) {
        if (temp_hdd[i].bus_type != HDD_BUS_DISABLED) {
            memcpy(&(ihdd[j]), &(temp_hdd[i]), sizeof(hard_disk_t));
            j++;
        }
    }

    memcpy(temp_hdd, ihdd, HDD_NUM * sizeof(hard_disk_t));
}
#endif

/**
 * @brief Names a drive's channel without its owner.
 *
 * The controller, or the bridge on a parallel port, is named on the group
 * row instead.
 */
static QString
busChannelName(const QModelIndex &idx)
{
    return Harddrives::channelName(idx.data(DataBus).toUInt(), idx.data(DataBusChannel).toUInt());
}

/**
 * @brief The channel as the list has it: on bus LPT, the port and, above
 *        it, the bridge.
 */
static uint8_t
listChannel(const hard_disk_t *hd)
{
    if (hd->bus_type == HDD_BUS_LPT)
        return hd->channel | (hd->lpt_bridge << 2);

    return hd->channel;
}

/** @brief A VHD image's footer; empty if there is none. */
static QByteArray
vhdFooter(QFile &file)
{
    /* The footer ends the file; a dynamic image also starts with a copy. */
    for (const qint64 offset : { file.size() - 512, qint64(0) }) {
        if ((offset < 0) || !file.seek(offset))
            continue;
        const QByteArray footer = file.read(512);
        if ((footer.size() == 512) && footer.startsWith("conectix"))
            return footer;
    }
    return {};
}

/** @brief The kind of a VHD image, from its footer: 2 fixed, 3 dynamic, 4 differencing; 0 if unknown. */
static quint32
vhdDiskType(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    const QByteArray footer = vhdFooter(file);
    return footer.isEmpty() ? 0 : qFromBigEndian<quint32>(footer.constData() + 60);
}

/**
 * @brief The parent of a differencing VHD, from its dynamic header: the
 *        absolute path it was made with, or else the parent's file name.
 */
static QString
vhdParent(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray footer = vhdFooter(file);
    if (footer.isEmpty() || !file.seek(qFromBigEndian<quint64>(footer.constData() + 16)))
        return {};
    const QByteArray header = file.read(1024);
    if ((header.size() != 1024) || !header.startsWith("cxsparse"))
        return {};

    /* Eight locators of 24 bytes; W2ku is the absolute path, in UTF-16LE. */
    for (int i = 0; i < 8; i++) {
        const char *locator = header.constData() + 576 + (i * 24);
        if (memcmp(locator, "W2ku", 4))
            continue;
        const quint32 length = qFromBigEndian<quint32>(locator + 8);
        if (!length || (length > 65536) || !file.seek(qFromBigEndian<quint64>(locator + 16)))
            break;
        const QByteArray data = file.read(length);
        if (data.size() == qint64(length))
            return QString::fromUtf16(reinterpret_cast<const char16_t *>(data.constData()), length / 2);
        break;
    }

    /* The parent's name, in UTF-16BE, up to 256 characters. */
    QString name;
    for (int i = 0; i < 256; i++) {
        const char16_t c = qFromBigEndian<quint16>(header.constData() + 64 + (i * 2));
        if (!c)
            break;
        name += QChar(c);
    }
    return name;
}

/**
 * @brief Names an image's format for the tooltip, from the file itself.
 *
 * @return The format, then any lines that go with it; empty if the image
 *         cannot be read.
 */
static QString
imageFormat(const QString &path, const QString &dataFile, const QString &parent)
{
    const QByteArray fn = path.toUtf8();
    if (fn.isEmpty())
        return {};

    if (image_is_qcow2(fn.constData(), 0)) {
        /* Version, clusters, data file and the backing chain. */
        char    description[2048];
        QString text = hdd_image_describe(fn.constData(), description, sizeof(description))
            ? QString::fromUtf8(description) : QStringLiteral("QCOW2");
        if (!dataFile.isEmpty() && !text.contains(dataFile))
            text += QStringLiteral("\n") % SettingsHarddisks::tr("Data file: %1").arg(dataFile);
        return text;
    }

    if (image_is_vhd(fn.constData(), 1)) {
        QString text;
        QString parentPath = parent;
        switch (vhdDiskType(path)) {
            case 2:  text = HarddiskDialog::tr("Fixed-size VHD"); break;
            case 3:  text = HarddiskDialog::tr("Dynamic-size VHD"); break;
            case 4:
                text = HarddiskDialog::tr("Differencing VHD");
                /* The configuration names the parent only once the emulator has opened the image. */
                if (parentPath.isEmpty())
                    parentPath = vhdParent(path);
                break;
            default: text = QStringLiteral("VHD"); break;
        }
        if (!parentPath.isEmpty())
            text += QStringLiteral("\n") % SettingsHarddisks::tr("Parent: %1").arg(QDir::fromNativeSeparators(parentPath));
        return text;
    }

    hdd_image_info_t info = {};
    if (hdd_image_probe(fn.constData(), &info) != HDD_IMAGE_OK)
        return {};
    switch (info.type) {
        case HDD_IMAGE_RAW:
            return info.is_block_device ? SettingsHarddisks::tr("Host disk") : HarddiskDialog::tr("Raw image");
        case HDD_IMAGE_HDI: return QStringLiteral("HDI");
        case HDD_IMAGE_HDX: return QStringLiteral("HDX");
        case HDD_IMAGE_NHD: return QStringLiteral("NHD");
        case HDD_IMAGE_THD: return QStringLiteral("THD");
        case HDD_IMAGE_SLH: return QStringLiteral("SLH");
        case HDD_IMAGE_V98: return QStringLiteral("Virtual98");
        case HDD_IMAGE_VHD: return QStringLiteral("VHD");
        default:            return {};
    }
}

QString
SettingsHarddisks::modelName(const QModelIndex &idx)
{
    const auto col    = idx.siblingAtColumn(ColumnBus);
    const int  preset = col.data(DataSpeedPreset).toInt();

    /* Only a generic drive on these buses reports a model of its own. */
    if (genericHDD(col.data(DataBus).toUInt(), preset)) {
        QStringList custom;
        for (const int role : { DataCustomVendor, DataCustomModel, DataCustomVersion }) {
            const QString part = col.data(role).toString().trimmed();
            if (!part.isEmpty())
                custom << part;
        }
        if (!custom.isEmpty())
            return custom.join(QLatin1Char(' '));
    }
    const char *name = hdd_preset_getname(preset);
    return name ? QObject::tr(name) : QString();
}

/** @brief The preset's spindle speed. */
static QString
speedFigures(int preset)
{
    const uint32_t rpm = hdd_preset_get_rpm(preset);
    return rpm ? SettingsHarddisks::tr("%1 RPM").arg(rpm) : QString();
}

/** @brief The row's tooltip: the image's full path, model, speed and format. */
static QString
diskToolTip(const QModelIndex &idx)
{
    const auto  file = idx.siblingAtColumn(ColumnFilename);
    QStringList lines;

    const QString path = file.data(Qt::UserRole).toString();
    if (!path.isEmpty())
        lines << SettingsHarddisks::tr("File path: %1").arg(path);
    const QString model = SettingsHarddisks::modelName(idx);
    if (!model.isEmpty())
        lines << SettingsHarddisks::tr("Model: %1").arg(model);
    const QString speed = speedFigures(idx.siblingAtColumn(ColumnBus).data(DataSpeedPreset).toInt());
    if (!speed.isEmpty())
        lines << SettingsHarddisks::tr("Speed: %1").arg(speed);
    const QString format = file.data(DataImageFormat).toString();
    if (!format.isEmpty())
        lines << SettingsHarddisks::tr("Image format: %1").arg(format);
    return lines.join(QLatin1Char('\n'));
}

static void
setDiskImage(QStandardItemModel *model, const QModelIndex &busIndex, const hard_disk_t *hd)
{
    const QString userPath = usr_path;
    const int     row      = busIndex.row();
    const auto    parent   = busIndex.parent();
    auto    filenameIndex = model->index(row, ColumnFilename, parent);
    QString fileName      = hd->fn;
    if (fileName.startsWith(userPath, Qt::CaseInsensitive))
        model->setData(filenameIndex, fileName.mid(userPath.size()));
    else
        model->setData(filenameIndex, fileName);

    model->setData(filenameIndex, fileName, Qt::UserRole);
    model->setData(filenameIndex, QString::fromUtf8(hd->qcow2_data_file), DataQcow2DataFile);
    model->setData(filenameIndex, QString::fromUtf8(hd->vhd_parent), DataParent);
    model->setData(filenameIndex, imageFormat(fileName, QString::fromUtf8(hd->qcow2_data_file), QString::fromUtf8(hd->vhd_parent)),
                   DataImageFormat);
    model->setData(busIndex, hd->safe_writes ? 1 : 0, DataSafeWrites);
    model->setData(busIndex, hd->create_86d != 0, DataCreate86D);

    model->setData(busIndex, hd->tracks, DataTracks);
    model->setData(busIndex, hd->hpc, DataHeads);
    model->setData(busIndex, hd->spt, DataSectors);
    uint64_t sector_size = 512u;
    if (hd->bus_type == HDD_BUS_SASI) {
        hdd_image_info_t info = {};
        if (hdd_image_probe(hd->fn, &info) == HDD_IMAGE_OK && info.sector_size)
            sector_size = info.sector_size;
        else if (image_is_hdi(hd->fn) || image_is_nhd(hd->fn, 0) || image_is_thd(hd->fn))
            sector_size = 256u;
    }
    const uint64_t bytes    = static_cast<uint64_t>(hd->tracks) * hd->hpc * hd->spt * sector_size;
    const uint64_t shownMiB = (hd->bus_type == HDD_BUS_SASI && sector_size == 256u)
        ? ((bytes + 0xfffffu) >> 20)
        : (bytes >> 20);
    QString strGeometry = QString("%1/%2/%3").arg(hd->tracks).arg(hd->hpc).arg(hd->spt);
    model->setData(model->index(row, ColumnGeometry, parent), strGeometry);
    model->setData(model->index(row, ColumnSize, parent), QString("%1 %2").arg(shownMiB).arg(SettingsHarddisks::tr("MiB")));
    model->setData(model->index(row, ColumnSize, parent), QVariant(Qt::AlignRight | Qt::AlignVCenter), Qt::TextAlignmentRole);
}

/**
 * @brief Adds a drive's row at the end, outside the groups, until regroup().
 *
 * @param priv The drive, a hard_disk_t.
 * @param slot Its index in hdd[].
 */
void
SettingsHarddisks::addRow(void *priv, int slot)
{
    hard_disk_t *hd = (hard_disk_t *) priv;

    auto    busIndex = ui->treeView->addDrive(slot);
    QString busName  = Harddrives::channelName(hd->bus_type, listChannel(hd));
    model->setData(busIndex, busName);
    model->setData(busIndex, hard_disk_icon, Qt::DecorationRole);
    model->setData(busIndex, hd->bus_type, DataBus);
    model->setData(busIndex, hd->bus_type, DataBusPrevious);
    model->setData(busIndex, listChannel(hd), DataBusChannel);
    model->setData(busIndex, listChannel(hd), DataBusChannelPrevious);
    Harddrives::busTrackClass->device_track(1, DEV_HDD, hd->bus_type, hd->channel);
    setDiskImage(model, busIndex, hd);
    model->setData(busIndex, hd->safe_writes ? 1 : 0, DataSafeWrites);
    model->setData(busIndex, hd->audio_profile, DataAudio);
    model->setData(busIndex, hd->vhd_blocksize, DataBlockSize);
    model->setData(busIndex, hd->speed_preset, DataSpeedPreset);
    model->setData(busIndex, QString::fromUtf8(hd->custom_vendor), DataCustomVendor);
    model->setData(busIndex, QString::fromUtf8(hd->custom_model), DataCustomModel);
    model->setData(busIndex, QString::fromUtf8(hd->custom_version), DataCustomVersion);
}

/** @brief The current drive at ColumnBus, or an invalid index. */
QModelIndex
SettingsHarddisks::currentDisk() const
{
    return ui->treeView->currentDrive();
}

/** @brief The drives at ColumnBus in the order shown. */
QList<QModelIndex>
SettingsHarddisks::disks() const
{
    return ui->treeView->drives();
}

/** @brief Enables New and Existing while there is room for another drive. */
void
SettingsHarddisks::updateAddButtons()
{
    const bool room = disks().size() < HDD_NUM;

    ui->pushButtonNew->setEnabled(room);
    ui->pushButtonExisting->setEnabled(room);
}

SettingsHarddisks::SettingsHarddisks(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsHarddisks)
{
    ui->setupUi(this);
    Harddrives::widenPopup(ui->comboBoxChannel);

    scSpeed = new SettingsCompleter(ui->comboBoxSpeed, nullptr);
    ui->speedLayout->insertWidget(1, DriveCatalog::makeBrowseButton(ui->hdControls, ui->comboBoxSpeed, DEV_HDD));

    hard_disk_icon = QIcon(":/settings/qt/icons/hard_disk.ico");

    model = new QStandardItemModel(0, 4, this);
    model->setHeaderData(ColumnBus, Qt::Horizontal, tr("Channel"));
    model->setHeaderData(ColumnFilename, Qt::Horizontal, tr("File"));
    model->setHeaderData(ColumnGeometry, Qt::Horizontal, tr("Geometry"));
    model->setHeaderData(ColumnSize, Qt::Horizontal, tr("Size"));
    ui->treeView->setModel(model);
    ui->treeView->header()->setStretchLastSection(false);
    ui->treeView->header()->setSectionResizeMode(ColumnFilename, QHeaderView::Stretch);
    ui->treeView->setRowToolTip(diskToolTip);

    ui->horizontalLayout_2->addStretch();
    Harddrives::setupDriveView(ui->treeView, ui->hdControls, ui->horizontalLayout_2, ui->pushButtonRemove,
                               [this](int) {
                                   return [this] {
                                       onTableRowChanged(currentDisk());
                                       emit driveChannelChanged();
                                   };
                               }, DEV_HDD);

    org_rows = 0;
    for (int i = 0; i < HDD_NUM; i++) {
        if (hdd[i].bus_type > 0) {
            addRow(&hdd[i], i);
            org_rows++;
        }
    }
    ui->treeView->regroup();
    updateAddButtons();
    for (int i = 0; i < model->columnCount(); i++)
        ui->treeView->resizeColumnToContents(i);

    /* Offered only in builds whose sync points wait for the host disk;
       otherwise it would protect nothing. A setting already stored is
       kept, and applies, either way. */
    checkBoxSafeWrites = new QCheckBox(tr("Safe writes (QCOW2): order every write on the host disk; slower"), ui->hdControls);
    checkBoxSafeWrites->setToolTip(tr("Keeps the image consistent if the host crashes or loses power, and makes the guest's cache flushes wait until its data is on the host disk."));
    checkBoxSafeWrites->setHidden(true);
    if (auto *grid = qobject_cast<QGridLayout *>(ui->hdControls->layout()))
        grid->addWidget(checkBoxSafeWrites, grid->rowCount(), 0, 1, grid->columnCount());
    connect(checkBoxSafeWrites, &QCheckBox::toggled, this, [this](bool checked) {
        auto idx = currentDisk();
        if (idx.isValid())
            model->setData(idx.siblingAtColumn(ColumnBus), checked ? 1 : 0, DataSafeWrites);
    });

#ifdef PHYSICAL_STORAGE
    checkBoxCreate86D = new QCheckBox(tr("Create 86D sidecar"), ui->hdControls);
    checkBoxCreate86D->setToolTip(tr("Save MFM/RLL magnetic state in a .86d file beside the disk image. Existing recordings are used even when unchecked."));
    ui->gridLayout->addWidget(checkBoxCreate86D, ui->gridLayout->rowCount(), 0, 1, ui->gridLayout->columnCount());
    connect(checkBoxCreate86D, &QCheckBox::toggled, this, [this](bool checked) {
        const auto idx = currentDisk();
        if (idx.isValid())
            model->setData(idx, checked, DataCreate86D);
    });
#endif

    connect(ui->treeView, &DriveTreeView::currentDriveChanged, this, &SettingsHarddisks::onTableRowChanged);
    onTableRowChanged(QModelIndex());

    Harddrives::populateBuses(ui->comboBoxBus->model());
    
    on_comboBoxBus_currentIndexChanged(0);

    const auto all = disks();
    if (!all.isEmpty())
        ui->treeView->setCurrentIndex(all.first());
}

SettingsHarddisks::~SettingsHarddisks()
{
    delete scSpeed;

    delete ui;
}

int
SettingsHarddisks::changed()
{
    int  has_changed = 0;
    auto list        = disks();

    has_changed |= (list.size() != org_rows);

    /* Compare each drive with its slot in hdd[], wherever it is shown now. */
    for (const auto &idx : list) {
        const int i = idx.data(DataSlot).toInt();
        if ((i < 0) || (i >= HDD_NUM)) {
            has_changed = 1;
            continue;
        }

        has_changed |= (hdd[i].bus_type      != idx.data(DataBus).toUInt());
        has_changed |= (listChannel(&hdd[i]) != idx.data(DataBusChannel).toUInt());
        has_changed |= (hdd[i].tracks        != idx.data(DataTracks).toUInt());
        has_changed |= (hdd[i].hpc           != idx.data(DataHeads).toUInt());
        has_changed |= (hdd[i].spt           != idx.data(DataSectors).toUInt());
        has_changed |= (hdd[i].speed_preset  != idx.siblingAtColumn(ColumnBus).data(DataSpeedPreset).toUInt());
        has_changed |= (hdd[i].audio_profile != idx.data(DataAudio).toUInt());
        has_changed |= (hdd[i].vhd_blocksize != idx.data(DataBlockSize).toUInt());
        has_changed |= (hdd[i].safe_writes   != idx.data(DataSafeWrites).toUInt());
        has_changed |= (hdd[i].create_86d != idx.data(DataCreate86D).toBool());
        has_changed |= (QString::fromUtf8(hdd[i].custom_vendor) != idx.siblingAtColumn(ColumnBus).data(DataCustomVendor).toString());
        has_changed |= (QString::fromUtf8(hdd[i].custom_model) != idx.siblingAtColumn(ColumnBus).data(DataCustomModel).toString());
        has_changed |= (QString::fromUtf8(hdd[i].custom_version) != idx.siblingAtColumn(ColumnBus).data(DataCustomVersion).toString());

        QByteArray fileName  = idx.siblingAtColumn(ColumnFilename).data(Qt::UserRole).toString().toUtf8();
        has_changed |= strcmp(hdd[i].fn, fileName.data());
    }

    return has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) : 0;
}

void
SettingsHarddisks::restore()
{
}

void
SettingsHarddisks::save(int soft)
{
    if (soft)
        return;

    memset(hdd, 0, sizeof(hdd));

    /* By slot, so that the grouping does not renumber the drives. */
    for (const auto &idx : disks()) {
        const int i = idx.data(DataSlot).toInt();
        if ((i < 0) || (i >= HDD_NUM))
            continue;
        hdd[i].bus_type      = idx.data(DataBus).toUInt();
        hdd[i].channel       = idx.data(DataBusChannel).toUInt();
        /* hdd[] has no "no channel": a drive that found no free channel on
           its bus takes the first, which another drive holds, as a drive
           left on its old channel number did before. */
        if (hdd[i].channel == CHANNEL_NONE)
            hdd[i].channel = 0;
        if (hdd[i].bus_type == HDD_BUS_LPT) {
            hdd[i].lpt_bridge = hdd[i].channel >> 2;
            hdd[i].channel &= 3;
        }
        hdd[i].tracks        = idx.data(DataTracks).toUInt();
        hdd[i].hpc           = idx.data(DataHeads).toUInt();
        hdd[i].spt           = idx.data(DataSectors).toUInt();
        hdd[i].speed_preset  = idx.siblingAtColumn(ColumnBus).data(DataSpeedPreset).toUInt();
        hdd[i].audio_profile = idx.data(DataAudio).toUInt();
        hdd[i].vhd_blocksize = idx.data(DataBlockSize).toUInt();
        QByteArray customVendor = idx.siblingAtColumn(ColumnBus).data(DataCustomVendor).toString().toUtf8();
        QByteArray customModel = idx.siblingAtColumn(ColumnBus).data(DataCustomModel).toString().toUtf8();
        QByteArray customVersion = idx.siblingAtColumn(ColumnBus).data(DataCustomVersion).toString().toUtf8();
        strncpy(hdd[i].custom_vendor, customVendor.constData(), sizeof(hdd[i].custom_vendor) - 1);
        strncpy(hdd[i].custom_model, customModel.constData(), sizeof(hdd[i].custom_model) - 1);
        strncpy(hdd[i].custom_version, customVersion.constData(), sizeof(hdd[i].custom_version) - 1);

        QByteArray fileName  = idx.siblingAtColumn(ColumnFilename).data(Qt::UserRole).toString().toUtf8();
        strncpy(hdd[i].fn, fileName.data(), sizeof(hdd[i].fn) - 1);
        QByteArray dataFile = idx.siblingAtColumn(ColumnFilename).data(DataQcow2DataFile).toString().toUtf8();
        strncpy(hdd[i].qcow2_data_file, dataFile.data(), sizeof(hdd[i].qcow2_data_file) - 1);
        QByteArray parent = idx.siblingAtColumn(ColumnFilename).data(DataParent).toString().toUtf8();
        strncpy(hdd[i].vhd_parent, parent.data(), sizeof(hdd[i].vhd_parent) - 1);
        hdd[i].safe_writes = idx.data(DataSafeWrites).toUInt() ? 1 : 0;
        hdd[i].create_86d = hdd[i].bus_type == HDD_BUS_MFM && idx.data(DataCreate86D).toBool();
        hdd[i].priv = nullptr;
    }
}

/**
 * @brief Brings the groups and channel names up to date.
 *
 * The machine, disk controllers and sound cards chosen on other pages
 * decide who owns each channel.
 */
void
SettingsHarddisks::showEvent(QShowEvent *event)
{
    ui->treeView->regroup();
    for (const auto &idx : disks()) {
        if (idx.data(DataBus).toUInt() == HDD_BUS_SCSI) {
            const int      rowChannel  = idx.data(DataBusChannel).toInt();
            const char    *ctrl        = Harddrives::scsiBusOwnerInternalName(rowChannel);
            const uint32_t rowSpeed    = idx.data(DataSpeedPreset).toUInt();
            const uint32_t resolved    = static_cast<uint32_t>(hdd_preset_resolve_for_scsi_controller(static_cast<int>(rowSpeed), ctrl));
            if (resolved != rowSpeed) {
                model->setData(idx, resolved, DataSpeedPreset);
                model->setData(idx, 0, DataAudio);
            }
        }
    }
    reloadBusChannels();

    const auto cur = currentDisk();
    if (cur.isValid()) {
        const uint32_t curBus     = cur.siblingAtColumn(ColumnBus).data(DataBus).toUInt();
        const int      curChannel = cur.siblingAtColumn(ColumnBus).data(DataBusChannel).toInt();
        const uint32_t curSpeed   = cur.siblingAtColumn(ColumnBus).data(DataSpeedPreset).toUInt();
        repopulateSpeeds(static_cast<int>(curBus), curChannel, curSpeed, false);

        auto *audioModel = ui->comboBoxAudio->model();
        auto  match      = audioModel->match(audioModel->index(0, 0), Qt::UserRole, cur.siblingAtColumn(ColumnBus).data(DataAudio).toUInt());
        if (!match.isEmpty())
            ui->comboBoxAudio->setCurrentIndex(match.first().row());
    }

    QWidget::showEvent(event);
}

void
SettingsHarddisks::reloadBusChannels()
{
    /* The drive keeps its channel: refilling the list passes the selection
       through the first row, which would move the drive there and back and
       clear that channel's use by another drive. */
    const QSignalBlocker blocker(ui->comboBoxChannel);
    const auto           selected = ui->comboBoxChannel->currentIndex();
    Harddrives::populateBusChannels(ui->comboBoxChannel->model(), ui->comboBoxBus->currentData().toInt(), Harddrives::busTrackClass, Harddrives::LptBridgesHdd);
    ui->comboBoxChannel->setCurrentIndex(selected);
    enableCurrentlySelectedChannel();
}

void
SettingsHarddisks::on_comboBoxBus_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    auto idx = currentDisk();
    if (idx.isValid()) {
        auto col = idx.siblingAtColumn(ColumnBus);
        if (ui->comboBoxBus->currentData().toInt() == HDD_BUS_SASI && col.data(DataBus).toInt() != HDD_BUS_SASI) {
            const QString    original = idx.siblingAtColumn(ColumnFilename).data(Qt::UserRole).toString();
            QString          path     = original;
            hdd_image_info_t info     = {};
            if (!Harddrives::prepareSasiImage(this, path, info)) {
                const QSignalBlocker blocker(ui->comboBoxBus);
                ui->comboBoxBus->setCurrentIndex(ui->comboBoxBus->findData(col.data(DataBus)));
                return;
            }
            if (path != original) {
                hard_disk_t hd = {};
                hd.bus_type    = HDD_BUS_SASI;
                hd.tracks      = info.cylinders;
                hd.hpc         = info.heads;
                hd.spt         = info.spt;
                qstrncpy(hd.fn, path.toUtf8().constData(), sizeof(hd.fn));
                setDiskImage(model, col, &hd);
            }
        }
        /* The drive gives up its channel on the old bus, and has none on the
           new one until a channel is picked below, or at all if none is
           free. */
        model->setData(col, ui->comboBoxBus->currentData(Qt::UserRole), DataBus);
        update86D(col);
        model->setData(col, CHANNEL_NONE, DataBusChannel);
        model->setData(col, busChannelName(col), Qt::DisplayRole);
        const uint8_t prevChannel = model->data(col, DataBusChannelPrevious).toUInt();
        if (prevChannel != CHANNEL_NONE)
            Harddrives::busTrackClass->device_track(0, DEV_HDD, model->data(col, DataBusPrevious).toInt(), prevChannel);
        model->setData(col, ui->comboBoxBus->currentData(Qt::UserRole), DataBusPrevious);
        model->setData(col, CHANNEL_NONE, DataBusChannelPrevious);
    }

    {
        /* Refilling the list selects its first row before the rows have
           their data: the drive must not take that channel. Leave none
           selected, so that picking the channel below always reaches
           on_comboBoxChannel_currentIndexChanged(). */
        const QSignalBlocker blocker(ui->comboBoxChannel);
        Harddrives::populateBusChannels(ui->comboBoxChannel->model(), ui->comboBoxBus->currentData().toInt(), Harddrives::busTrackClass, Harddrives::LptBridgesHdd);
        ui->comboBoxChannel->setCurrentIndex(-1);
    }
    int chanIdx = 0;

    switch (ui->comboBoxBus->currentData().toInt()) {
        case HDD_BUS_MFM:
            chanIdx = (Harddrives::busTrackClass->next_free_mfm_channel());
            break;
        case HDD_BUS_SASI:
            chanIdx = (Harddrives::busTrackClass->next_free_sasi_channel());
            break;
        case HDD_BUS_XTA:
            chanIdx = (Harddrives::busTrackClass->next_free_xta_channel());
            break;
        case HDD_BUS_ESDI:
            chanIdx = (Harddrives::busTrackClass->next_free_esdi_channel());
            break;
        case HDD_BUS_ATAPI:
        case HDD_BUS_IDE:
            chanIdx = (Harddrives::busTrackClass->next_free_ide_channel());
            break;
        case HDD_BUS_SCSI:
            chanIdx = (Harddrives::busTrackClass->next_free_scsi_id());
            break;
        case HDD_BUS_LPT:
            /* The port's first entry: the OnSpec 90c26. */
            chanIdx = (Harddrives::busTrackClass->next_free_lpt_port());
            if (chanIdx != CHANNEL_NONE)
                chanIdx *= HDD_LPT_BRIDGES;
            break;
    }

    if (chanIdx == CHANNEL_NONE)
        chanIdx = -1;
    ui->comboBoxChannel->setCurrentIndex(chanIdx);
    if (chanIdx < 0) {
        const int      curBus      = ui->comboBoxBus->currentData().toInt();
        const uint32_t curRowSpeed = idx.isValid() ? idx.siblingAtColumn(ColumnBus).data(DataSpeedPreset).toUInt()
                                                   : ui->comboBoxSpeed->currentData(Qt::UserRole).toUInt();
        repopulateSpeeds(curBus, -1, curRowSpeed, true);
    }
    /* On another bus, the drive may be another controller's. */
    if (idx.isValid())
        ui->treeView->regroup();
    ui->treeView->resizeColumnToContents(ColumnBus);
}

void
SettingsHarddisks::on_comboBoxChannel_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    const int curBus     = ui->comboBoxBus->currentData().toInt();
    const int curChannel = ui->comboBoxChannel->currentData(Qt::UserRole).toInt();
    auto      idx        = currentDisk();
    uint32_t  curSpeed   = ui->comboBoxSpeed->currentData(Qt::UserRole).toUInt();
    if (idx.isValid()) {
        auto col = idx.siblingAtColumn(ColumnBus);
        model->setData(col, ui->comboBoxChannel->currentData(Qt::UserRole), DataBusChannel);
        model->setData(col, busChannelName(col), Qt::DisplayRole);
        /* The drive holds one channel at a time: the one it had, if any,
           goes before the new one is taken. */
        const uint8_t prevChannel = model->data(col, DataBusChannelPrevious).toUInt();
        const uint8_t channel     = model->data(col, DataBusChannel).toUInt();
        if (prevChannel != CHANNEL_NONE)
            Harddrives::busTrackClass->device_track(0, DEV_HDD, model->data(col, DataBus).toInt(), prevChannel);
        if (channel != CHANNEL_NONE)
            Harddrives::busTrackClass->device_track(1, DEV_HDD, model->data(col, DataBus).toInt(), channel);
        model->setData(col, ui->comboBoxChannel->currentData(Qt::UserRole), DataBusChannelPrevious);
        curSpeed = idx.siblingAtColumn(ColumnBus).data(DataSpeedPreset).toUInt();
        ui->treeView->regroup();
        ui->treeView->resizeColumnToContents(ColumnBus);
        emit driveChannelChanged();
    }
    repopulateSpeeds(curBus, curChannel, curSpeed, true);
}

void
SettingsHarddisks::enableCurrentlySelectedChannel()
{
    const auto *item_model = qobject_cast<QStandardItemModel *>(ui->comboBoxChannel->model());
    const auto  index      = ui->comboBoxChannel->currentIndex();
    auto       *item       = item_model->item(index);
    if (item)
        item->setEnabled(true);

    /* On bus LPT the drive may change its bridge and keep its port. */
    if ((index >= 0) && (ui->comboBoxBus->currentData().toInt() == HDD_BUS_LPT)) {
        const int first = index - (index % HDD_LPT_BRIDGES);

        for (int i = first; i < (first + HDD_LPT_BRIDGES); i++) {
            auto *other = item_model->item(i);
            if (other && Harddrives::lptPortEnabled(first / HDD_LPT_BRIDGES))
                other->setEnabled(true);
        }
    }
}

void
SettingsHarddisks::on_comboBoxSpeed_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    auto idx = currentDisk();
    if (idx.isValid()) {
        auto col = idx.siblingAtColumn(ColumnBus);
        model->setData(col, ui->comboBoxSpeed->currentData(Qt::UserRole), DataSpeedPreset);

        /* Reset audio profile to None when speed/model changes */
        model->setData(col, 0, DataAudio);
    }
    
    /* Repopulate audio profiles based on the selected speed preset's RPM */
    populateAudioProfiles();
    onTableRowChanged(currentDisk());
}

void
SettingsHarddisks::on_pushButtonConfigure_clicked()
{
    auto idx = currentDisk();
    if (!idx.isValid())
        return;

    const uint32_t bus   = idx.siblingAtColumn(ColumnBus).data(DataBus).toUInt();
    const uint32_t speed = idx.siblingAtColumn(ColumnBus).data(DataSpeedPreset).toUInt();
    if (!genericHDD(bus, speed))
        return;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("[Generic HDD] Device Configuration"));
    auto *layout = new QFormLayout(&dialog);
    util::setupFormLayout(layout);
    auto *vendor = new QLineEdit(idx.siblingAtColumn(ColumnBus).data(DataCustomVendor).toString(), &dialog);
    auto *product = new QLineEdit(idx.siblingAtColumn(ColumnBus).data(DataCustomModel).toString(), &dialog);
    auto *version = new QLineEdit(idx.siblingAtColumn(ColumnBus).data(DataCustomVersion).toString(), &dialog);
    vendor->setMaxLength(8);
    product->setMaxLength(40);
    version->setMaxLength(4);
    layout->addRow(tr("Brand:"), vendor);
    layout->addRow(tr("Model:"), product);
    layout->addRow(tr("Revision:"), version);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() == QDialog::Accepted) {
        const auto col = idx.siblingAtColumn(ColumnBus);
        model->setData(col, vendor->text(), DataCustomVendor);
        model->setData(col, product->text(), DataCustomModel);
        model->setData(col, version->text(), DataCustomVersion);
    }
}

void
SettingsHarddisks::repopulateSpeeds(int bus, int channel, uint32_t preferredSpeed, bool updateSelectedRow)
{
    {
        const QSignalBlocker blocker(ui->comboBoxSpeed);
        Harddrives::populateSpeeds(ui->comboBoxSpeed->model(), scSpeed, bus, channel);

        auto *speeds = ui->comboBoxSpeed->model();
        auto  match  = speeds->match(speeds->index(0, 0), Qt::UserRole, preferredSpeed);
        ui->comboBoxSpeed->setCurrentIndex(match.isEmpty() ? 0 : match.first().row());
    }

    const uint32_t resolvedSpeed = ui->comboBoxSpeed->currentData(Qt::UserRole).toUInt();
    if (updateSelectedRow) {
        auto idx = currentDisk();
        if (idx.isValid() && (resolvedSpeed != preferredSpeed)) {
            auto col = idx.siblingAtColumn(ColumnBus);
            model->setData(col, resolvedSpeed, DataSpeedPreset);
            model->setData(col, 0, DataAudio);
        }
    }

    populateAudioProfiles();
    ui->pushButtonConfigure->setEnabled(genericHDD(static_cast<uint32_t>(bus), resolvedSpeed));
}

void
SettingsHarddisks::populateAudioProfiles()
{
    ui->comboBoxAudio->clear();
    
    /* Get RPM from currently selected speed preset */
    uint32_t target_rpm = hdd_preset_get_rpm(ui->comboBoxSpeed->currentData(Qt::UserRole).toUInt());
    
    /* Populate audio profile combobox with matching RPM profiles */
    int profile_count = hdd_audio_get_profile_count();
    if (!profile_count) {
        /* If no profiles found, add "None" and disable the combobox */
        ui->comboBoxAudio->addItem(tr("None"), 0);
        ui->comboBoxAudio->setEnabled(false);
    } else
        for (int i = 0; i < profile_count; i++) {
            const char *name = hdd_audio_get_profile_name(i);
            uint32_t profile_rpm = hdd_audio_get_profile_rpm(i);
            /* Include profile if it has no RPM set (0) or matches target RPM */
            if (name && (profile_rpm == 0 || profile_rpm == target_rpm))
                ui->comboBoxAudio->addItem(tr(name), i);
        }
}

void
SettingsHarddisks::on_comboBoxAudio_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    auto idx = currentDisk();

    if (idx.isValid())
        model->setData(idx.siblingAtColumn(ColumnBus), ui->comboBoxAudio->currentData(Qt::UserRole).toUInt(), DataAudio);
}

void
SettingsHarddisks::update86D(const QModelIndex &idx)
{
    if (!checkBoxCreate86D)
        return;
    const QSignalBlocker blocker(checkBoxCreate86D);
    const auto bus = idx.data(DataBus).toUInt();
    const auto path = idx.siblingAtColumn(ColumnFilename).data(Qt::UserRole).toString();
    checkBoxCreate86D->setVisible(bus == HDD_BUS_MFM && !path.endsWith(".86h", Qt::CaseInsensitive));
    checkBoxCreate86D->setChecked(idx.data(DataCreate86D).toBool());
}

void
SettingsHarddisks::onTableRowChanged(const QModelIndex &currentRow)
{
    /* Moving the rows about in regroup() changes nothing. */
    if (ui->treeView->isRegrouping())
        return;

    /* A group row counts as no drive. */
    const QModelIndex current = (currentRow.isValid() && !currentRow.siblingAtColumn(ColumnBus).data(DriveTreeView::DataGroup).toBool())
        ? currentRow : QModelIndex();

    update86D(current.siblingAtColumn(ColumnBus));
    bool hidden = !current.isValid();
    ui->labelBus->setHidden(hidden);
    ui->labelChannel->setHidden(hidden);
    ui->labelSpeed->setHidden(hidden);
    ui->labelAudio->setHidden(hidden);
    ui->comboBoxBus->setHidden(hidden);
    ui->comboBoxChannel->setHidden(hidden);
    ui->comboBoxSpeed->setHidden(hidden);
    ui->comboBoxAudio->setHidden(hidden);
    ui->pushButtonConfigure->setHidden(hidden);

    {
        const QByteArray fn = current.siblingAtColumn(ColumnFilename).data(Qt::UserRole).toString().toUtf8();
        QSignalBlocker   blocker(checkBoxSafeWrites);
        checkBoxSafeWrites->setHidden(hidden || !qcow2_syncs_to_disk() || !image_is_qcow2(fn.constData(), 0));
        checkBoxSafeWrites->setChecked(current.siblingAtColumn(ColumnBus).data(DataSafeWrites).toUInt() != 0);
    }

    uint32_t bus        = current.siblingAtColumn(ColumnBus).data(DataBus).toUInt();
    uint32_t busChannel = current.siblingAtColumn(ColumnBus).data(DataBusChannel).toUInt();
    uint32_t speed      = current.siblingAtColumn(ColumnBus).data(DataSpeedPreset).toUInt();
    uint32_t audio      = hidden ? -1 : current.siblingAtColumn(ColumnBus).data(DataAudio).toUInt();
    ui->pushButtonConfigure->setHidden(hidden ||
                                       (bus != HDD_BUS_IDE && bus != HDD_BUS_ATAPI && bus != HDD_BUS_SCSI &&
                                        bus != HDD_BUS_LPT));

    {
        /* Only show the drive's bus and channel: the handlers would move it
           to another channel. A drive with no channel shows none. */
        const QSignalBlocker busBlocker(ui->comboBoxBus);
        const QSignalBlocker channelBlocker(ui->comboBoxChannel);
        const int            busIndex = ui->comboBoxBus->findData(bus);
        if (busIndex >= 0)
            ui->comboBoxBus->setCurrentIndex(busIndex);
        Harddrives::populateBusChannels(ui->comboBoxChannel->model(), ui->comboBoxBus->currentData().toInt(), Harddrives::busTrackClass, Harddrives::LptBridgesHdd);
        ui->comboBoxChannel->setCurrentIndex(ui->comboBoxChannel->findData(busChannel));
    }

    if (!hidden)
        repopulateSpeeds(static_cast<int>(bus), static_cast<int>(busChannel), speed, true);
    else
        populateAudioProfiles();

    const int audioIndex = ui->comboBoxAudio->findData(audio);
    if (audioIndex >= 0)
        ui->comboBoxAudio->setCurrentIndex(audioIndex);

    reloadBusChannels();
}

void
SettingsHarddisks::addDriveFromDialog(Ui::SettingsHarddisks *ui, const HarddiskDialog &dlg)
{
    QByteArray fn = dlg.fileName().toUtf8();

    hard_disk_t hd;
    memset(&hd, 0, sizeof(hd));

    hd.bus_type = dlg.bus();
    hd.channel  = dlg.channel();
    if (hd.bus_type == HDD_BUS_LPT) {
        hd.lpt_bridge = hd.channel >> 2;
        hd.channel &= 3;
    }
    hd.tracks   = dlg.cylinders();
    hd.hpc      = dlg.heads();
    hd.spt      = dlg.sectors();
    strncpy(hd.fn, fn.data(), sizeof(hd.fn) - 1);
    hd.speed_preset = dlg.speed();

    const int slot = ui->treeView->freeSlot(HDD_NUM);
    if (slot < 0)
        return;
    addRow(&hd, slot);
    ui->treeView->regroup();
    for (int i = 0; i < model->columnCount(); i++)
        ui->treeView->resizeColumnToContents(i);
    updateAddButtons();
}

void
SettingsHarddisks::on_pushButtonNew_clicked()
{
    addDisk(this, false);
}

void
SettingsHarddisks::on_pushButtonExisting_clicked()
{
    addDisk(this, true);
}

void
SettingsHarddisks::addDisk(QWidget *owner, bool existing, int unit, int bus)
{
    HarddiskDialog dialog(existing, owner);
    if (unit >= 0 && !dialog.selectUnit(bus, unit))
        return;
    if (dialog.exec() == QDialog::Accepted) {
        addDriveFromDialog(ui, dialog);
        reloadBusChannels();
    }
}

void
SettingsHarddisks::on_pushButtonRemove_clicked()
{
    removeDisk();
}

void
SettingsHarddisks::removeDisk()
{
    auto idx = currentDisk();
    if (!idx.isValid())
        return;

    const auto    col     = idx.siblingAtColumn(ColumnBus);
    const uint8_t channel = model->data(col, DataBusChannelPrevious).toUInt();
    if (channel != CHANNEL_NONE)
        Harddrives::busTrackClass->device_track(0, DEV_HDD, model->data(col, DataBus).toInt(), channel);

    ui->treeView->removeDrive(col);
    updateAddButtons();
    for (int i = 0; i < model->columnCount(); i++)
        ui->treeView->resizeColumnToContents(i);
}
