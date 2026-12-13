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
#include <cstdint>
#include <cstdio>

extern "C" {
#include <86box/86box.h>
#include <86box/hdd.h>
#include <86box/hdd_audio.h>
#include <86box/qcow2.h>
}

#include <QStandardItemModel>
#include <QSignalBlocker>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>

#include "qt_settings_completer.hpp"

#include "qt_harddiskdialog.hpp"

#include "qt_settingsharddisks.hpp"
#include <QStringBuilder>
#include <QGridLayout>
#include <QCheckBox>
#include "ui_qt_settingsharddisks.h"

#include "qt_harddrive_common.hpp"
#include "qt_settings_bus_tracking.hpp"
#include "qt_preferences.hpp"
#include "qt_defs.hpp"
#include "qt_util.hpp"

const int ColumnBus       = 0;
const int ColumnFilename  = 1;
const int ColumnGeometry  = 2;
const int ColumnSpeed     = 3;

const int DataBus                = Qt::UserRole;
const int DataBusChannel         = Qt::UserRole + 1;
const int DataBusPrevious        = Qt::UserRole + 2;
const int DataBusChannelPrevious = Qt::UserRole + 3;
const int DataCustomVendor        = Qt::UserRole + 4;
const int DataCustomModel         = Qt::UserRole + 5;
const int DataCustomVersion       = Qt::UserRole + 6;
const int DataSafeWrites          = Qt::UserRole + 7; /* ColumnBus */
const int DataQcow2DataFile       = Qt::UserRole + 8; /* ColumnFilename */
const int DataParent              = Qt::UserRole + 9; /* ColumnFilename */

QIcon hard_disk_icon;

static bool
genericHDD(uint32_t bus, uint32_t speed)
{
    return (bus == HDD_BUS_IDE || bus == HDD_BUS_ATAPI || bus == HDD_BUS_SCSI || bus == HDD_BUS_LPT) &&
           hdd_preset_is_generic(speed);
}

uint64_t               ic[HDD_NUM] = { 0 };
uint64_t               ih[HDD_NUM] = { 0 };
uint64_t               is[HDD_NUM] = { 0 };
uint64_t               ia[HDD_NUM] = { 0 };
uint64_t               ib[HDD_NUM] = { 0 };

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

static QString
busChannelName(uint8_t bus, uint8_t channel)
{
    if ((bus == HDD_BUS_LPT) && (channel != CHANNEL_NONE))
        return QString("LPT%1 (%2)").arg((channel & 3) + 1).arg(Harddrives::lptBridgeName(channel >> 2));

    return Harddrives::BusChannelName(bus, channel);
}

static QString
busChannelName(const QModelIndex &idx)
{
    return busChannelName(idx.data(DataBus).toUInt(), idx.data(DataBusChannel).toUInt());
}

/* The channel of the list: on bus LPT the port and, above it, the bridge. */
static uint8_t
listChannel(const hard_disk_t *hd)
{
    if (hd->bus_type == HDD_BUS_LPT)
        return hd->channel | (hd->lpt_bridge << 2);

    return hd->channel;
}

void
SettingsHarddisks::addRow(QAbstractItemModel *model, void *priv)
{
    const QString userPath = usr_path;
    int           row      = model->rowCount();
    hard_disk_t  *hd       = (hard_disk_t *) priv;

    model->insertRow(row);

    auto    busIndex = model->index(row, ColumnBus);
    QString busName  = busChannelName(hd->bus_type, listChannel(hd));
    model->setData(busIndex, busName);
    model->setData(busIndex, hard_disk_icon, Qt::DecorationRole);
    model->setData(busIndex, hd->bus_type, DataBus);
    model->setData(busIndex, hd->bus_type, DataBusPrevious);
    model->setData(busIndex, listChannel(hd), DataBusChannel);
    model->setData(busIndex, listChannel(hd), DataBusChannelPrevious);
    Harddrives::busTrackClass->device_track(1, DEV_HDD, hd->bus_type, hd->channel);
    auto    filenameIndex = model->index(row, ColumnFilename);
    QString fileName      = hd->fn;
    if (fileName.startsWith(userPath, Qt::CaseInsensitive))
        model->setData(filenameIndex, fileName.mid(userPath.size()));
    else
        model->setData(filenameIndex, fileName);

    model->setData(filenameIndex, fileName, Qt::UserRole);
    model->setData(filenameIndex, QString::fromUtf8(hd->qcow2_data_file), DataQcow2DataFile);
    model->setData(filenameIndex, QString::fromUtf8(hd->vhd_parent), DataParent);
    model->setData(busIndex, hd->safe_writes ? 1 : 0, DataSafeWrites);
    {
        /* For QCOW2 images: format, clusters and the backing chain. */
        char description[2048];
        if (hdd_image_describe(hd->fn, description, sizeof(description)))
            model->setData(filenameIndex, QString(fileName % QStringLiteral("\n") % QString::fromUtf8(description)), Qt::ToolTipRole);
    }

    ic[row] = hd->tracks;
    ih[row] = hd->hpc;
    is[row] = hd->spt;
    ia[row] = hd->audio_profile;
    ib[row] = hd->vhd_blocksize;
    uint64_t sector_size = 512u;
    if (hd->bus_type == HDD_BUS_SASI) {
        hdd_image_info_t info = {};
        if (hdd_image_probe(hd->fn, &info) == HDD_IMAGE_OK && info.sector_size)
            sector_size = info.sector_size;
        else if (image_is_hdi(hd->fn) || image_is_nhd(hd->fn, 0))
            sector_size = 256u;
    }
    const uint64_t bytes    = static_cast<uint64_t>(hd->tracks) * hd->hpc * hd->spt * sector_size;
    const uint64_t shownMiB = (hd->bus_type == HDD_BUS_SASI && sector_size == 256u)
        ? ((bytes + 0xfffffu) >> 20)
        : (bytes >> 20);
    QString strGeometry = QString("%1, %2, %3 (%4 %5)").arg(hd->tracks).arg(hd->hpc).arg(hd->spt).arg(shownMiB).arg(tr("MiB"));
    model->setData(model->index(row, ColumnGeometry), strGeometry);
    auto speedIndex = model->index(row, ColumnSpeed);
    model->setData(speedIndex, QObject::tr(hdd_preset_getname(hd->speed_preset)));
    model->setData(speedIndex, hd->speed_preset, Qt::UserRole);
    model->setData(speedIndex, QString::fromUtf8(hd->custom_vendor), DataCustomVendor);
    model->setData(speedIndex, QString::fromUtf8(hd->custom_model), DataCustomModel);
    model->setData(speedIndex, QString::fromUtf8(hd->custom_version), DataCustomVersion);
   
}

SettingsHarddisks::SettingsHarddisks(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsHarddisks)
{
    ui->setupUi(this);
    Harddrives::widenPopup(ui->comboBoxChannel);

    scSpeed = new SettingsCompleter(ui->comboBoxSpeed, nullptr);

    hard_disk_icon = QIcon(":/settings/qt/icons/hard_disk.ico");

    QAbstractItemModel *model = new QStandardItemModel(0, 4, this);
    model->setHeaderData(ColumnBus, Qt::Horizontal, tr("Bus"));
    model->setHeaderData(ColumnFilename, Qt::Horizontal, tr("File"));
    model->setHeaderData(ColumnGeometry, Qt::Horizontal, tr("Geometry"));
    model->setHeaderData(ColumnSpeed, Qt::Horizontal, tr("Model"));
    ui->treeView->setModel(model);

    org_rows = 0;
    for (int i = 0; i < HDD_NUM; i++) {
        if (hdd[i].bus_type > 0) {
            addRow(model, &hdd[i]);
            org_rows++;
        }
    }
    if (model->rowCount() == HDD_NUM) {
        ui->pushButtonNew->setEnabled(false);
        ui->pushButtonExisting->setEnabled(false);
    }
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
        auto idx = ui->treeView->selectionModel()->currentIndex();
        if (idx.isValid())
            ui->treeView->model()->setData(idx.siblingAtColumn(ColumnBus), checked ? 1 : 0, DataSafeWrites);
    });

    auto *tableSelectionModel = ui->treeView->selectionModel();
    connect(tableSelectionModel, &QItemSelectionModel::currentRowChanged, this, &SettingsHarddisks::onTableRowChanged);
    onTableRowChanged(QModelIndex());

    Harddrives::populateBuses(ui->comboBoxBus->model());
    
    on_comboBoxBus_currentIndexChanged(0);

    if (model->rowCount() > 0)
        ui->treeView->setCurrentIndex(model->index(0, 0));
}

SettingsHarddisks::~SettingsHarddisks()
{
    delete scSpeed;

    delete ui;
}

int
SettingsHarddisks::changed()
{
    int has_changed = 0;

    auto *model = ui->treeView->model();
    int   rows  = model->rowCount();

    has_changed |= (rows != org_rows);

    for (int i = 0; i < rows; ++i) {
        auto idx             = model->index(i, ColumnBus);
        has_changed |= (hdd[i].bus_type      != idx.data(DataBus).toUInt());
        has_changed |= (listChannel(&hdd[i]) != idx.data(DataBusChannel).toUInt());
        has_changed |= (hdd[i].tracks        != ic[i]);
        has_changed |= (hdd[i].hpc           != ih[i]);
        has_changed |= (hdd[i].spt           != is[i]);
        has_changed |= (hdd[i].speed_preset  != idx.siblingAtColumn(ColumnSpeed).data(Qt::UserRole).toUInt());
        has_changed |= (hdd[i].audio_profile != ia[i]);
        has_changed |= (hdd[i].vhd_blocksize != ib[i]);
        has_changed |= (hdd[i].safe_writes   != idx.data(DataSafeWrites).toUInt());
        has_changed |= (QString::fromUtf8(hdd[i].custom_vendor) != idx.siblingAtColumn(ColumnSpeed).data(DataCustomVendor).toString());
        has_changed |= (QString::fromUtf8(hdd[i].custom_model) != idx.siblingAtColumn(ColumnSpeed).data(DataCustomModel).toString());
        has_changed |= (QString::fromUtf8(hdd[i].custom_version) != idx.siblingAtColumn(ColumnSpeed).data(DataCustomVersion).toString());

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

    auto *model = ui->treeView->model();
    int   rows  = model->rowCount();
    for (int i = 0; i < rows; ++i) {
        auto idx             = model->index(i, ColumnBus);
        hdd[i].bus_type      = idx.data(DataBus).toUInt();
        hdd[i].channel       = idx.data(DataBusChannel).toUInt();
        if (hdd[i].bus_type == HDD_BUS_LPT) {
            hdd[i].lpt_bridge = hdd[i].channel >> 2;
            hdd[i].channel &= 3;
        }
        hdd[i].tracks        = ic[i];
        hdd[i].hpc           = ih[i];
        hdd[i].spt           = is[i];
        hdd[i].speed_preset  = idx.siblingAtColumn(ColumnSpeed).data(Qt::UserRole).toUInt();
        hdd[i].audio_profile = ia[i];
        hdd[i].vhd_blocksize = ib[i];
        QByteArray customVendor = idx.siblingAtColumn(ColumnSpeed).data(DataCustomVendor).toString().toUtf8();
        QByteArray customModel = idx.siblingAtColumn(ColumnSpeed).data(DataCustomModel).toString().toUtf8();
        QByteArray customVersion = idx.siblingAtColumn(ColumnSpeed).data(DataCustomVersion).toString().toUtf8();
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
        hdd[i].priv = nullptr;
    }
}

/* The machine, disk controllers and sound cards chosen on other pages
   decide who has each IDE channel: bring the names up to date. */
void
SettingsHarddisks::showEvent(QShowEvent *event)
{
    /* As Harddrives::refreshBusNames(), with the bridge of a disk on LPT. */
    auto *model = ui->treeView->model();
    for (int row = 0; row < model->rowCount(); row++) {
        const auto idx = model->index(row, ColumnBus);

        model->setData(idx, busChannelName(idx));

        if (idx.data(DataBus).toUInt() == HDD_BUS_SCSI) {
            const int      rowChannel  = idx.data(DataBusChannel).toInt();
            const char    *ctrl        = Harddrives::scsiBusOwnerInternalName(rowChannel);
            auto           speedIdx    = model->index(row, ColumnSpeed);
            const uint32_t rowSpeed    = speedIdx.data(Qt::UserRole).toUInt();
            const uint32_t resolved    = static_cast<uint32_t>(hdd_preset_resolve_for_scsi_controller(static_cast<int>(rowSpeed), ctrl));
            if (resolved != rowSpeed) {
                model->setData(speedIdx, resolved, Qt::UserRole);
                model->setData(speedIdx, QObject::tr(hdd_preset_getname(resolved)));
                ia[row] = 0;
                ui->treeView->resizeColumnToContents(ColumnSpeed);
            }
        }
    }
    reloadBusChannels();

    const auto cur = ui->treeView->selectionModel()->currentIndex();
    if (cur.isValid()) {
        const uint32_t curBus     = cur.siblingAtColumn(ColumnBus).data(DataBus).toUInt();
        const int      curChannel = cur.siblingAtColumn(ColumnBus).data(DataBusChannel).toInt();
        const uint32_t curSpeed   = cur.siblingAtColumn(ColumnSpeed).data(Qt::UserRole).toUInt();
        repopulateSpeeds(static_cast<int>(curBus), curChannel, curSpeed, false);

        auto *audioModel = ui->comboBoxAudio->model();
        auto  match      = audioModel->match(audioModel->index(0, 0), Qt::UserRole, static_cast<uint32_t>(ia[cur.row()]));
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

    auto idx = ui->treeView->selectionModel()->currentIndex();
    if (idx.isValid()) {
        auto *model = ui->treeView->model();
        auto  col   = idx.siblingAtColumn(ColumnBus);
        model->setData(col, ui->comboBoxBus->currentData(Qt::UserRole), DataBus);
        model->setData(col, busChannelName(col), Qt::DisplayRole);
        /* The drive gives up its channel on the old bus, and has none on the
           new one until a channel is picked below. */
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

    ui->comboBoxChannel->setCurrentIndex(chanIdx);
    if (chanIdx < 0) {
        const int      curBus      = ui->comboBoxBus->currentData().toInt();
        const uint32_t curRowSpeed = idx.isValid() ? idx.siblingAtColumn(ColumnSpeed).data(Qt::UserRole).toUInt()
                                                   : ui->comboBoxSpeed->currentData(Qt::UserRole).toUInt();
        repopulateSpeeds(curBus, -1, curRowSpeed, true);
    }
    ui->treeView->resizeColumnToContents(ColumnBus);
}

void
SettingsHarddisks::on_comboBoxChannel_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    const int curBus     = ui->comboBoxBus->currentData().toInt();
    const int curChannel = ui->comboBoxChannel->currentData(Qt::UserRole).toInt();
    auto      idx        = ui->treeView->selectionModel()->currentIndex();
    uint32_t  curSpeed   = ui->comboBoxSpeed->currentData(Qt::UserRole).toUInt();
    if (idx.isValid()) {
        auto *model = ui->treeView->model();
        auto  col   = idx.siblingAtColumn(ColumnBus);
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
        ui->treeView->resizeColumnToContents(ColumnBus);
        curSpeed = idx.siblingAtColumn(ColumnSpeed).data(Qt::UserRole).toUInt();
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

    auto idx = ui->treeView->selectionModel()->currentIndex();
    if (idx.isValid()) {
        auto *model = ui->treeView->model();
        auto  col   = idx.siblingAtColumn(ColumnSpeed);
        model->setData(col, ui->comboBoxSpeed->currentData(Qt::UserRole), Qt::UserRole);
        model->setData(col, QObject::tr(hdd_preset_getname(ui->comboBoxSpeed->currentData(Qt::UserRole).toUInt())));
        
        /* Reset audio profile to None when speed/model changes */
        ia[idx.row()] = 0;
        ui->treeView->resizeColumnToContents(ColumnSpeed);
    }
    
    /* Repopulate audio profiles based on the selected speed preset's RPM */
    populateAudioProfiles();
    onTableRowChanged(ui->treeView->selectionModel()->currentIndex());
}

void
SettingsHarddisks::on_pushButtonConfigure_clicked()
{
    auto idx = ui->treeView->selectionModel()->currentIndex();
    if (!idx.isValid())
        return;

    const uint32_t bus      = idx.siblingAtColumn(ColumnBus).data(DataBus).toUInt();
    const int      channel  = idx.siblingAtColumn(ColumnBus).data(DataBusChannel).toInt();
    const uint32_t speed    = idx.siblingAtColumn(ColumnSpeed).data(Qt::UserRole).toUInt();
    const bool     forceNec = (bus == HDD_BUS_SCSI) &&
                              hdd_scsi_controller_requires_nec_scsi1(Harddrives::scsiBusOwnerInternalName(channel));
    if (!genericHDD(bus, speed))
        return;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("[Generic HDD] Device Configuration"));
    auto *layout = new QFormLayout(&dialog);
    util::setupFormLayout(layout);
    auto *vendor = new QLineEdit(forceNec ? QStringLiteral("NEC")
                                          : idx.siblingAtColumn(ColumnSpeed).data(DataCustomVendor).toString(),
                                 &dialog);
    auto *model = new QLineEdit(idx.siblingAtColumn(ColumnSpeed).data(DataCustomModel).toString(), &dialog);
    auto *version = new QLineEdit(idx.siblingAtColumn(ColumnSpeed).data(DataCustomVersion).toString(), &dialog);
    vendor->setMaxLength(8);
    vendor->setEnabled(!forceNec);
    model->setMaxLength(40);
    version->setMaxLength(4);
    layout->addRow(tr("Brand:"), vendor);
    layout->addRow(tr("Model:"), model);
    layout->addRow(tr("Revision:"), version);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() == QDialog::Accepted) {
        auto *speedColumn = ui->treeView->model();
        speedColumn->setData(idx.siblingAtColumn(ColumnSpeed), forceNec ? QStringLiteral("NEC") : vendor->text(), DataCustomVendor);
        speedColumn->setData(idx.siblingAtColumn(ColumnSpeed), model->text(), DataCustomModel);
        speedColumn->setData(idx.siblingAtColumn(ColumnSpeed), version->text(), DataCustomVersion);
    }
}

void
SettingsHarddisks::repopulateSpeeds(int bus, int channel, uint32_t preferredSpeed, bool updateSelectedRow)
{
    {
        const QSignalBlocker blocker(ui->comboBoxSpeed);
        Harddrives::populateSpeeds(ui->comboBoxSpeed->model(), scSpeed, bus, channel);

        auto *model = ui->comboBoxSpeed->model();
        auto  match = model->match(model->index(0, 0), Qt::UserRole, preferredSpeed);
        ui->comboBoxSpeed->setCurrentIndex(match.isEmpty() ? 0 : match.first().row());
    }

    const uint32_t resolvedSpeed = ui->comboBoxSpeed->currentData(Qt::UserRole).toUInt();
    if (updateSelectedRow) {
        auto idx = ui->treeView->selectionModel()->currentIndex();
        if (idx.isValid() && (resolvedSpeed != preferredSpeed)) {
            auto *model = ui->treeView->model();
            auto  col   = idx.siblingAtColumn(ColumnSpeed);
            model->setData(col, resolvedSpeed, Qt::UserRole);
            model->setData(col, QObject::tr(hdd_preset_getname(resolvedSpeed)));
            ia[idx.row()] = 0;
            ui->treeView->resizeColumnToContents(ColumnSpeed);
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

    auto idx = ui->treeView->selectionModel()->currentIndex();

    if (idx.isValid())
        ia[idx.row()] = ui->comboBoxAudio->currentData(Qt::UserRole).toInt();
}

void
SettingsHarddisks::onTableRowChanged(const QModelIndex &current)
{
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
    uint32_t speed      = current.siblingAtColumn(ColumnSpeed).data(Qt::UserRole).toUInt();
    uint32_t audio      = hidden ? -1 : ia[current.row()];
    ui->pushButtonConfigure->setHidden(hidden ||
                                       (bus != HDD_BUS_IDE && bus != HDD_BUS_ATAPI && bus != HDD_BUS_SCSI &&
                                        bus != HDD_BUS_LPT));

    const int busIndex = ui->comboBoxBus->findData(bus);
    if (busIndex >= 0)
        ui->comboBoxBus->setCurrentIndex(busIndex);

    const int channelIndex = ui->comboBoxChannel->findData(busChannel);
    if (channelIndex >= 0)
        ui->comboBoxChannel->setCurrentIndex(channelIndex);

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

    addRow(ui->treeView->model(), &hd);
    for (int i = 0; i < ui->treeView->model()->columnCount(); i++)
        ui->treeView->resizeColumnToContents(i);
    if (ui->treeView->model()->rowCount() == HDD_NUM) {
        ui->pushButtonNew->setEnabled(false);
        ui->pushButtonExisting->setEnabled(false);
    }
}

void
SettingsHarddisks::on_pushButtonNew_clicked()
{
    HarddiskDialog dialog(false, this);
    switch (dialog.exec()) {
        case QDialog::Accepted:
            addDriveFromDialog(ui, dialog);
            reloadBusChannels();
            break;
    }
}

void
SettingsHarddisks::on_pushButtonExisting_clicked()
{
    HarddiskDialog dialog(true, this);
    switch (dialog.exec()) {
        case QDialog::Accepted:
            addDriveFromDialog(ui, dialog);
            reloadBusChannels();
            break;
    }
}

void
SettingsHarddisks::on_pushButtonRemove_clicked()
{
    auto idx = ui->treeView->selectionModel()->currentIndex();
    if (!idx.isValid())
        return;

    auto      *model = ui->treeView->model();
    const auto col   = idx.siblingAtColumn(ColumnBus);
    const uint8_t channel = model->data(col, DataBusChannelPrevious).toUInt();
    if (channel != CHANNEL_NONE)
        Harddrives::busTrackClass->device_track(0, DEV_HDD, model->data(col, DataBus).toInt(), channel);
    /* Shift the per-row values of the following disks up by one, so that
       they stay in step with the model rows. */
    const int row = idx.row();
    for (int i = row; i < (HDD_NUM - 1); i++) {
        ic[i] = ic[i + 1];
        ih[i] = ih[i + 1];
        is[i] = is[i + 1];
        ia[i] = ia[i + 1];
        ib[i] = ib[i + 1];
    }
    ic[HDD_NUM - 1] = 0;
    ih[HDD_NUM - 1] = 0;
    is[HDD_NUM - 1] = 0;
    ia[HDD_NUM - 1] = 0;
    ib[HDD_NUM - 1] = 0;
    model->removeRow(row);
    ui->pushButtonNew->setEnabled(true);
    ui->pushButtonExisting->setEnabled(true);
    for (int i = 0; i < ui->treeView->model()->columnCount(); i++)
        ui->treeView->resizeColumnToContents(i);
}
