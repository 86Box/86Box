/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Hard disk dialog code.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2022 Cacodemon345
 */
#include "qt_harddiskdialog.hpp"
#include "ui_qt_harddiskdialog.h"

extern "C" {
#include <86box/86box.h>
#include <86box/machine.h>
#include <86box/qcow2.h>
#include <86box/plat.h>
#include <86box/hdd.h>
}

#include <thread>

#include <QMessageBox>
#include <QHBoxLayout>
#include <QComboBox>
#include <QDebug>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QProgressDialog>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStringBuilder>
#include <QStringList>

#include "qt_settings.hpp"
#include "qt_settings_bus_tracking.hpp"
#include "qt_harddrive_common.hpp"
#include "qt_models_common.hpp"
#include "qt_util.hpp"

/* comboBoxFormat entries carry their IMG_FMT_* value; the `filters` list
   follows the same order. */
static constexpr int DEFAULT_DISK_FORMAT = IMG_FMT_VHD_DYNAMIC;

/* Machine selected in Settings, falling back to the running machine. */
static int
harddiskDialogMachine()
{
    return (Settings::settings != nullptr) ? Settings::settings->currentMachine() : machine;
}

static bool
isDifferencingFormat(int format)
{
    return (format == IMG_FMT_VHD_DIFF) || (format == IMG_FMT_QCOW2_DIFF);
}

/* Formats whose data area is written out in full unless the file is sparse. */
static bool
isRawDataFormat(int format)
{
    return (format == IMG_FMT_RAW) || (format == IMG_FMT_HDI) || (format == IMG_FMT_HDX);
}

HarddiskDialog::HarddiskDialog(bool existing, QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::HarddiskDialog)
    , existingImageDialog(existing)
{
    ui->setupUi(this);

    /* The geometry row is a single horizontal layout, so its first label no
       longer shares the grid's label column. Give every label in that column
       the same minimum width to keep the input fields vertically aligned. */
    {
        const QList<QLabel *> columnLabels = { ui->labelFileName, ui->labelCylinders,
                                               ui->labelSize, ui->labelBus, ui->labelSpeed,
                                               ui->labelFormat, ui->labelBlockSize };
        int labelWidth = 0;

        for (QLabel *label : columnLabels)
            labelWidth = qMax(labelWidth, label->sizeHint().width());
        for (QLabel *label : columnLabels)
            label->setMinimumWidth(labelWidth);
    }

    Harddrives::widenPopup(ui->comboBoxChannel);

    scSpeed = new SettingsCompleter(ui->comboBoxSpeed, nullptr);

    /* Before the format list: filling it already selects a format. */
    comboBoxAllocation = new QComboBox(this);
    comboBoxAllocation->addItem(tr("Sparse"), HDD_IMAGE_ALLOC_SPARSE);
    comboBoxAllocation->setItemData(0, tr("Create the image instantly; it takes disk space only as data is written. Needs a file system that supports sparse files."), Qt::ToolTipRole);
    comboBoxAllocation->addItem(tr("Preallocated"), HDD_IMAGE_ALLOC_PREALLOC);
    comboBoxAllocation->setItemData(1, tr("Reserve all of the disk space now without writing it. Where the file system cannot, the image is written with zeros."), Qt::ToolTipRole);
    comboBoxAllocation->addItem(tr("None"), HDD_IMAGE_ALLOC_ZERO);
    comboBoxAllocation->setItemData(2, tr("Write the whole image with zeros."), Qt::ToolTipRole);
    {
        auto *row    = new QWidget(this);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        ui->gridLayout->removeWidget(ui->comboBoxBlockSize);
        layout->addWidget(ui->comboBoxBlockSize, 1);
        layout->addWidget(comboBoxAllocation, 1);
        ui->gridLayout->addWidget(row, 6, 1, 1, 8);
    }
    auto *model = ui->comboBoxFormat->model();
    model->insertRows(0, 8);
    model->setData(model->index(0, 0), tr("Raw image (.img)"));
    model->setData(model->index(0, 0), IMG_FMT_RAW, Qt::UserRole);
    model->setData(model->index(1, 0), tr("HDI image (.hdi)"));
    model->setData(model->index(1, 0), IMG_FMT_HDI, Qt::UserRole);
    model->setData(model->index(2, 0), tr("HDX image (.hdx)"));
    model->setData(model->index(2, 0), IMG_FMT_HDX, Qt::UserRole);
    model->setData(model->index(3, 0), tr("Fixed-size VHD (.vhd)"));
    model->setData(model->index(3, 0), IMG_FMT_VHD_FIXED, Qt::UserRole);
    model->setData(model->index(4, 0), tr("Dynamic-size VHD (.vhd)"));
    model->setData(model->index(4, 0), IMG_FMT_VHD_DYNAMIC, Qt::UserRole);
    model->setData(model->index(5, 0), tr("Differencing VHD (.vhd)"));
    model->setData(model->index(5, 0), IMG_FMT_VHD_DIFF, Qt::UserRole);
    model->setData(model->index(6, 0), tr("QCOW2 image (.qcow2)"));
    model->setData(model->index(6, 0), IMG_FMT_QCOW2, Qt::UserRole);
    model->setData(model->index(7, 0), tr("Differencing QCOW2 image (.qcow2)"));
    model->setData(model->index(7, 0), IMG_FMT_QCOW2_DIFF, Qt::UserRole);

    populateBlockSizes(false);

    ui->comboBoxBlockSize->hide();
    ui->labelBlockSize->hide();
    comboBoxAllocation->hide();

    Harddrives::populateBuses(ui->comboBoxBus->model());
    const int ideIndex = ui->comboBoxBus->findData(HDD_BUS_IDE);
    if (ideIndex >= 0)
        ui->comboBoxBus->setCurrentIndex(ideIndex);

    model = ui->comboBoxType->model();
    for (int i = 0; i < HDD_TABLE_COUNT; i++) {
        uint64_t size    = ((uint64_t) hdd_table[i][0]) * hdd_table[i][1] * hdd_table[i][2];
        uint32_t size_mb = size >> 11LL;
        QString  text    = tr("%1 MB (CHS: %2, %3, %4)").arg(size_mb).arg(hdd_table[i][0]).arg(hdd_table[i][1]).arg(hdd_table[i][2]);
        Models::AddEntry(model, text, i);
    }
    Models::AddEntry(model, tr("Custom…"), HDD_TABLE_COUNT);
    Models::AddEntry(model, tr("Custom (large)…"), HDD_TABLE_COUNT + 1);

    ui->lineEditSize->setValidator(new QIntValidator());
    fileReady_ = false;
    updateOkButton();

    filters = QStringList({ tr("Raw image") % util::DlgFilter({ "img" }, true),
                            tr("HDI image") % util::DlgFilter({ "hdi" }, true),
                            tr("HDX image") % util::DlgFilter({ "hdx" }, true),
                            tr("Fixed-size VHD") % util::DlgFilter({ "vhd" }, true),
                            tr("Dynamic-size VHD") % util::DlgFilter({ "vhd" }, true),
                            tr("Differencing VHD") % util::DlgFilter({ "vhd" }, true),
                            tr("QCOW2 image") % util::DlgFilter({ "qcow2" }, true),
                            tr("Differencing QCOW2 image") % util::DlgFilter({ "qcow2" }, true) });

    /* Editing a path invalidates the previous probe. A new image needs only
       a name, while an existing image must pass the probe below. */
    connect(ui->fileField, &FileField::fileTextEntered, this, [this](const QString &path) {
        fileReady_ = !existingImageDialog && !path.isEmpty();
        updateOkButton();
    });

    if (existing) {
        ui->fileField->setFilter(tr("Hard disk images") % util::DlgFilter({ "hd?", "nhd", "thd", "slh", "im?", "vhd", "qcow2", "qcow" }) % tr("All files") % util::DlgFilter({ "*" }, true));

        setWindowTitle(tr("Add Existing Hard Disk"));
        ui->lineEditCylinders->setEnabled(false);
        ui->lineEditHeads->setEnabled(false);
        ui->lineEditSectors->setEnabled(false);
        ui->lineEditSize->setEnabled(false);
        ui->comboBoxType->setEnabled(false);

        ui->comboBoxFormat->hide();
        ui->labelFormat->hide();

        connect(ui->fileField, &FileField::fileSelected, this, &HarddiskDialog::onExistingFileSelected);
    } else {
        ui->fileField->setFilter(filters.join(";;"));

        setWindowTitle(tr("Add New Hard Disk"));
        ui->fileField->setCreateFile(true);

        connect(ui->fileField, &FileField::fileSelected, this, [this](const QString &, bool precheck) {
            if (precheck)
                return;
            int filter = filters.indexOf(ui->fileField->selectedFilter());
            if (filter > -1)
                ui->comboBoxFormat->setCurrentIndex(filter);
        });
        // Set the default format to Dynamic-size VHD. Do it last after everything is set up
        // so the currentIndexChanged signal can do what is needed
        setImageFormat(DEFAULT_DISK_FORMAT);
        ui->fileField->setselectedFilter(filters.value(ui->comboBoxFormat->currentIndex()));
    }

    updateSectorSizeOptions();
}

HarddiskDialog::~HarddiskDialog()
{
    delete scSpeed;

    delete ui;
}

uint8_t
HarddiskDialog::bus() const
{
    return static_cast<uint8_t>(ui->comboBoxBus->currentData().toUInt());
}

uint8_t
HarddiskDialog::channel() const
{
    return (ui->comboBoxChannel->currentIndex() >= 0)
        ? static_cast<uint8_t>(ui->comboBoxChannel->currentData().toUInt())
        : CHANNEL_NONE;
}

QString
HarddiskDialog::fileName() const
{
    return ui->fileField->fileName();
}

int
HarddiskDialog::imageFormat() const
{
    return ui->comboBoxFormat->currentData(Qt::UserRole).toInt();
}

void
HarddiskDialog::setImageFormat(int format)
{
    const int index = ui->comboBoxFormat->findData(format, Qt::UserRole);
    if (index >= 0)
        ui->comboBoxFormat->setCurrentIndex(index);
}

uint32_t
HarddiskDialog::speed() const
{
    return static_cast<uint32_t>(ui->comboBoxSpeed->currentData().toUInt());
}

void
HarddiskDialog::on_comboBoxFormat_currentIndexChanged(int index)
{
    restoreDefaultFormatAfterSasi = false;
    const int format = ui->comboBoxFormat->itemData(index, Qt::UserRole).toInt();
    updateSectorSizeOptions();
    bool      enabled;
    if (isDifferencingFormat(format)) { /* The parent decides the geometry; disable the fields. */
        enabled = false;
        ui->lineEditCylinders->setText(tr("(N/A)"));
        ui->lineEditHeads->setText(tr("(N/A)"));
        ui->lineEditSectors->setText(tr("(N/A)"));
        ui->lineEditSize->setText(tr("(N/A)"));
    } else {
        enabled = true;
        ui->lineEditCylinders->setText(QString::number(cylinders_));
        ui->lineEditHeads->setText(QString::number(heads_));
        ui->lineEditSectors->setText(QString::number(sectors_));
        recalcSize();
    }
    ui->lineEditCylinders->setEnabled(enabled);
    ui->lineEditHeads->setEnabled(enabled);
    ui->lineEditSectors->setEnabled(enabled);
    ui->lineEditSize->setEnabled(enabled);
    ui->comboBoxType->setEnabled(enabled);

    const bool qcow2 = (format == IMG_FMT_QCOW2) || (format == IMG_FMT_QCOW2_DIFF);
    const bool rawData   = isRawDataFormat(format);
    const bool blockSize = (format == IMG_FMT_VHD_DYNAMIC) || (format == IMG_FMT_VHD_DIFF) || qcow2;
    if (blockSize)
        populateBlockSizes(qcow2);
    ui->comboBoxBlockSize->setVisible(blockSize);
    /* The row's label names whichever of its settings applies. */
    if (rawData)
        ui->labelBlockSize->setText(tr("Allocation:"));
    else if (qcow2)
        ui->labelBlockSize->setText(tr("Cluster size:"));
    else
        ui->labelBlockSize->setText(tr("Block Size:"));
    ui->labelBlockSize->setVisible(rawData || blockSize);
    comboBoxAllocation->setVisible(rawData);
    ui->fileField->setselectedFilter(filters.value(index));
}

void
HarddiskDialog::populateBlockSizes(bool qcow2)
{
    if (blockSizeKind == (qcow2 ? 1 : 0))
        return;
    blockSizeKind = qcow2 ? 1 : 0;

    ui->comboBoxBlockSize->clear();
    if (qcow2) {
        for (uint32_t size = 4096; size <= QCOW2_MAX_CLUSTER_SIZE; size <<= 1) {
            const QString text = (size >= (1u << 20)) ? tr("%1 MiB").arg(size >> 20) : tr("%1 KiB").arg(size >> 10);
            ui->comboBoxBlockSize->addItem(text, size);
        }
        ui->comboBoxBlockSize->setCurrentIndex(ui->comboBoxBlockSize->findData(QCOW2_DEFAULT_CLUSTER_SIZE));
    } else {
        ui->comboBoxBlockSize->addItem(tr("Large blocks (2 MB)"), HDD_VHD_BLOCK_LARGE);
        ui->comboBoxBlockSize->addItem(tr("Small blocks (512 KB)"), HDD_VHD_BLOCK_SMALL);
    }
}

/* An existing QCOW2 image whose parent is not where the image says: offer
   to point it at the parent's new place. */
bool
HarddiskDialog::relinkQcow2Parent(const QByteArray &fileName)
{
    char stored[1280] = "";
    hdd_image_qcow2_backing_name(fileName.constData(), stored, sizeof(stored));

    if (QMessageBox::question(this, tr("Parent image not found"),
                              tr("The parent image of this QCOW2 image was not found:\n%1\n\nDo you want to locate it?")
                                  .arg(QString::fromUtf8(stored)))
        != QMessageBox::Yes)
        return false;

    const QString parent = QFileDialog::getOpenFileName(
        this, tr("Select the parent image"), QFileInfo(QString::fromUtf8(fileName)).absolutePath(),
        tr("Hard disk images") % util::DlgFilter({ "qcow2", "qcow", "img", "vhd" }) % tr("All files") % util::DlgFilter({ "*" }, true));
    if (parent.isEmpty())
        return false;

    const int res = hdd_image_qcow2_relink(fileName.constData(), parent.toUtf8().constData());
    if (res != HDD_IMAGE_OK) {
        QMessageBox::critical(this, tr("Unable to write file"),
                              (res == HDD_IMAGE_ERR_UNSUPPORTED) ? tr("A differencing QCOW2 image needs a QCOW2, VHD or raw parent image.")
                                                                 : tr("Could not change the parent image."));
        return false;
    }
    return true;
}

static void
qt_hdd_progress_cb(int percent, void *priv)
{
    auto *dlg = static_cast<HarddiskDialog *>(priv);
    emit dlg->fileProgress(percent);
}

void
HarddiskDialog::onCreateNewFile()
{
    auto       fileName     = ui->fileField->fileName();
    QByteArray fileNameUtf8 = fileName.toUtf8();

    /* Check if this is a block device - if so, handle it as "existing" disk */
    if (plat_is_block_device(fileNameUtf8.data())) {
        hdd_image_info_t info = {};
        if (hdd_image_probe(fileNameUtf8.data(), &info) != HDD_IMAGE_OK) {
            QMessageBox::critical(this, tr("Unable to read device"), tr("Could not determine block device size. Make sure you have permission to access this device."));
            return;
        }

        if (info.cylinders > max_cylinders) {
            QMessageBox::critical(this, tr("Device too large"), tr("Block device is too large to be used as a hard disk."));
            return;
        }

        cylinders_ = info.cylinders;
        heads_     = info.heads;
        sectors_   = info.spt;

        ui->lineEditCylinders->setText(QString::number(cylinders_));
        ui->lineEditHeads->setText(QString::number(heads_));
        ui->lineEditSectors->setText(QString::number(sectors_));
        ui->lineEditSize->setText(QString::number(info.size_bytes >> 20));

        QMessageBox::information(this, tr("Block device detected"),
                                 tr("Detected block device: %1\nSize: %2 MB\nGeometry (CHS): %3, %4, %5")
                                     .arg(fileName)
                                     .arg(info.size_bytes >> 20)
                                     .arg(cylinders_)
                                     .arg(heads_)
                                     .arg(sectors_));

        setResult(QDialog::Accepted);
        return;
    }

    FILE *fp = plat_fopen(fileNameUtf8.data(), "rb");
    if (fp != NULL) {
        fclose(fp);
        QMessageBox::StandardButton btn = QMessageBox::warning(this, tr("Disk image file already exists"), tr("The selected file will be overwritten. Are you sure you want to use it?"), QMessageBox::Yes | QMessageBox::No);
        if (btn == QMessageBox::No)
            return;
    }

    for (auto &curObject : children()) {
        if (qobject_cast<QWidget *>(curObject))
            qobject_cast<QWidget *>(curObject)->setDisabled(true);
    }

    ui->progressBar->setEnabled(true);
    setResult(QDialog::Rejected);
    const int      img_format  = imageFormat();
    const uint32_t sector_size = sectorSize();
    const quint64  size        = static_cast<uint64_t>(cylinders_) * heads_ * sectors_ * sector_size;
    if (!isDifferencingFormat(img_format) && size > 0x1FFFFFFE00LL) {
        QMessageBox::critical(this, tr("Disk image too large"), tr("Disk images cannot be larger than 127 GB."));
        return;
    }
    if (img_format == IMG_FMT_HDI && size >= 0x100000000LL) {
        QMessageBox::critical(this, tr("Disk image too large"), tr("HDI disk images cannot be larger than 4 GB."));
        return;
    }

    QString expectedSuffix;
    switch (img_format) {
        case IMG_FMT_HDI:
            expectedSuffix = "hdi";
            break;
        case IMG_FMT_HDX:
            expectedSuffix = "hdx";
            break;
        case IMG_FMT_VHD_FIXED:
        case IMG_FMT_VHD_DYNAMIC:
        case IMG_FMT_VHD_DIFF:
            expectedSuffix = "vhd";
            break;
        case IMG_FMT_QCOW2:
        case IMG_FMT_QCOW2_DIFF:
            expectedSuffix = "qcow2";
            break;
    }
    if (!expectedSuffix.isEmpty()) {
        QFileInfo fileInfo(fileName);
        if (fileInfo.suffix().compare(expectedSuffix, Qt::CaseInsensitive) != 0) {
            fileName = QString("%1.%2").arg(fileName, expectedSuffix);
            ui->fileField->setFileName(fileName);
        }
    }
    QFileInfo fi(fileName);
    fileName = (fi.isRelative() && !fi.filePath().isEmpty()) ? usr_path + fi.filePath() : fi.filePath();
    ui->fileField->setFileName(fileName);
    fileNameUtf8 = fileName.toUtf8();

    QByteArray vhdParentUtf8;
    if (img_format == IMG_FMT_VHD_DIFF) {
        QString vhdParent = QFileDialog::getOpenFileName(
            this,
            tr("Select the parent VHD"),
            QString(),
            tr("VHD files") % util::DlgFilter({ "vhd" }) % tr("All files") % util::DlgFilter({ "*" }, true));

        if (vhdParent.isEmpty())
            return;
        vhdParentUtf8 = vhdParent.toUtf8();
    } else if (img_format == IMG_FMT_QCOW2_DIFF) {
        /* A QCOW2 image can sit on top of a QCOW2, VHD or raw image. */
        QString vhdParent = QFileDialog::getOpenFileName(
            this,
            tr("Select the parent image"),
            QString(),
            tr("QCOW2, VHD and raw images") % util::DlgFilter({ "qcow2", "qcow", "vhd", "img" }) % tr("All files") % util::DlgFilter({ "*" }, true));

        if (vhdParent.isEmpty())
            return;
        vhdParentUtf8 = vhdParent.toUtf8();
    }

    const int  rawAlloc    = isRawDataFormat(img_format) ? comboBoxAllocation->currentData().toInt() : HDD_IMAGE_ALLOC_DEFAULT;
    /* Preallocation falls back to writing zeros where the host cannot do it. */
    const bool hasProgress = (isRawDataFormat(img_format) && (rawAlloc != HDD_IMAGE_ALLOC_SPARSE)) || (img_format == IMG_FMT_VHD_FIXED);
    if (hasProgress) {
        connect(this, &HarddiskDialog::fileProgress, this, [this](int value) {
            ui->progressBar->setValue(value);
            QApplication::processEvents();
        });
        ui->progressBar->setVisible(true);
    }

    hdd_image_create_params_t params = {};
    params.path          = fileNameUtf8.constData();
    params.format        = img_format;
    params.cylinders     = cylinders_;
    params.heads         = heads_;
    params.spt           = sectors_;
    params.sector_size   = sector_size;
    params.raw_alloc     = rawAlloc;
    if ((img_format == IMG_FMT_QCOW2) || (img_format == IMG_FMT_QCOW2_DIFF)) {
        params.vhd_blocksize      = HDD_VHD_BLOCK_LARGE;
        params.qcow2_cluster_size = ui->comboBoxBlockSize->currentData().toUInt();
    } else
        params.vhd_blocksize = (ui->comboBoxBlockSize->currentIndex() == 0) ? HDD_VHD_BLOCK_LARGE : HDD_VHD_BLOCK_SMALL;
    params.vhd_parent    = vhdParentUtf8.isEmpty() ? nullptr : vhdParentUtf8.constData();
    params.progress_cb   = hasProgress ? qt_hdd_progress_cb : nullptr;
    params.progress_priv = hasProgress ? this : nullptr;

    const int res = hdd_image_create(&params);
    if (res != HDD_IMAGE_OK) {
        if (res == HDD_IMAGE_ERR_TOO_LARGE)
            QMessageBox::critical(this, tr("Disk image too large"),
                                  img_format == IMG_FMT_HDI ? tr("HDI disk images cannot be larger than 4 GB.") : tr("Disk images cannot be larger than 127 GB."));
        else if ((img_format == IMG_FMT_QCOW2_DIFF) && (res == HDD_IMAGE_ERR_UNSUPPORTED))
            QMessageBox::critical(this, tr("Unsupported parent image"), tr("A differencing QCOW2 image needs a QCOW2, VHD or raw parent image."));
        else if ((img_format == IMG_FMT_QCOW2_DIFF) && (res == HDD_IMAGE_ERR_OPEN))
            QMessageBox::critical(this, tr("Unable to read file"), tr("Failed to read the parent image.") % QChar(' ') % tr("Make sure the file exists and is readable."));
        else
            QMessageBox::critical(this, tr("Unable to write file"),
                                  tr("Failed to write the disk image.") % QChar(' ') % tr("Make sure the file is being saved to a writable directory."));
        return;
    }

    if ((img_format == IMG_FMT_VHD_FIXED) || (img_format == IMG_FMT_VHD_DYNAMIC) || isDifferencingFormat(img_format)) {
        ui->lineEditCylinders->setText(QString::number(params.cylinders));
        ui->lineEditHeads->setText(QString::number(params.heads));
        ui->lineEditSectors->setText(QString::number(params.spt));
        cylinders_ = params.cylinders;
        heads_     = params.heads;
        sectors_   = params.spt;
    }

    if (!isDifferencingFormat(img_format))
        QMessageBox::information(this, tr("Disk image created"), tr("The disk image has been successfully created.") % QStringLiteral("\n\n") % tr("Remember to partition and format the newly-created drive."));
    setResult(QDialog::Accepted);
}

void
HarddiskDialog::recalcSelection()
{
    int selection = HDD_TABLE_COUNT;
    for (int i = 0; i < HDD_TABLE_COUNT; i++) {
        if ((cylinders_ == hdd_table[i][0]) && (heads_ == hdd_table[i][1]) && (sectors_ == hdd_table[i][2]))
            selection = i;
    }
    if ((selection == HDD_TABLE_COUNT) && (heads_ == 16) && (sectors_ == 63)) {
        selection = HDD_TABLE_COUNT + 1;
    }
    ui->comboBoxType->setCurrentIndex(selection);
}

void
HarddiskDialog::onExistingFileSelected(const QString &fileName, bool precheck)
{
    fileReady_ = false;
    updateOkButton();
    if (fileName.isEmpty())
        return;

    /* A modal prompt can finish editing the path and emit fileSelected again. */
    const QSignalBlocker blocker(ui->fileField);
    const QByteArray     fileNameUtf8 = fileName.toUtf8();
    hdd_image_info_t     info         = {};

    ui->lineEditSectorSize->setText(QStringLiteral("512"));
    ui->lineEditSectorSize->setEnabled(false);

    int res = hdd_image_probe(fileNameUtf8.constData(), &info);
    if (res == HDD_IMAGE_ERR_VHD_TIMESTAMP) {
        QMessageBox::StandardButton btn = QMessageBox::warning(this, tr("Parent and child disk timestamps do not match"), tr("Parent and child disk timestamps do not match. This could mean that the parent image was modified after the differencing image was created.\n\nIt can also happen if the image files were moved or copied, or by a bug in the program that created this disk.\n\nDo you want to fix the timestamps?"), QMessageBox::Yes | QMessageBox::No);
        if (btn == QMessageBox::Yes) {
            if (hdd_image_fix_vhd_timestamp(fileNameUtf8.constData()) != HDD_IMAGE_OK) {
                QMessageBox::critical(this, tr("Error"), tr("Could not fix VHD timestamp."));
                return;
            }
            res = hdd_image_probe(fileNameUtf8.constData(), &info);
        } else {
            return;
        }
    }

    if ((res == HDD_IMAGE_ERR_BACKING) && !precheck && relinkQcow2Parent(fileNameUtf8))
        res = hdd_image_probe(fileNameUtf8.constData(), &info);

    if (res != HDD_IMAGE_OK) {
        if (res == HDD_IMAGE_ERR_BACKING) {
            if (!precheck)
                QMessageBox::critical(this, tr("Unable to read file"), tr("The parent image of this disk image cannot be read."));
        } else if (plat_is_block_device(fileNameUtf8.constData())) {
            if (!precheck) {
                QMessageBox::critical(this, tr("Unable to read device"),
                                      tr("Could not determine block device size. Make sure you have permission to access this device."));
            }
        } else if (res == HDD_IMAGE_ERR_UNSUPPORTED || res == HDD_IMAGE_ERR_TRUNCATED) {
            QMessageBox::critical(this, tr("Unsupported disk image"), tr("Invalid disk image header or unsupported sector size."));
        } else if (!precheck) {
            QMessageBox::critical(this, tr("Unable to read file"), tr("Failed to read the disk image.") % QChar(' ') % tr("Make sure the file exists and is readable."));
        }
        return;
    }

    if (info.sector_size == 256 && HDD_IMAGE_IS_PC98_NATIVE(info.type)) {
        const int busIndex = ui->comboBoxBus->findData(Harddrives::pc98Bus256(bus()));
        if (busIndex >= 0)
            ui->comboBoxBus->setCurrentIndex(busIndex);
    }

    sasiBlocked_ = false;
    if (bus() == HDD_BUS_SASI && HDD_IMAGE_IS_PC98_NATIVE(info.type)) {
        QString path = fileName;
        sasiBlocked_ = !Harddrives::prepareSasiImage(this, path, info);
        if (path != fileName)
            ui->fileField->setFileName(path);
    }

    const uint32_t sector_size = info.sector_size;
    const uint32_t sectors     = info.spt;
    const uint32_t heads       = info.heads;
    const uint32_t cylinders   = info.cylinders;

    if (info.is_block_device && ((sectors > max_sectors) || (heads > max_heads) || (cylinders > max_cylinders))) {
        QMessageBox::critical(this, tr("Device too large"), tr("Block device is too large to be used as a hard disk."));
        return;
    }

    if (!sectors || !heads || !cylinders || (sectors > max_sectors) || (heads > max_heads) || (cylinders > max_cylinders)) {
        QMessageBox::critical(this, tr("Unable to read file"), tr("Failed to read the disk image.") % QChar(' ') % tr("Make sure the file exists and is readable."));
        return;
    }

    heads_              = heads;
    sectors_            = sectors;
    cylinders_          = cylinders;
    existingSectorSize_ = sector_size ? sector_size : 512u;
    ui->lineEditCylinders->setText(QString::number(cylinders));
    ui->lineEditHeads->setText(QString::number(heads));
    ui->lineEditSectors->setText(QString::number(sectors));
    ui->lineEditSectorSize->setText(QString::number(existingSectorSize_));
    ui->lineEditSectorSize->setEnabled(false);
    recalcSize();
    recalcSelection();

    ui->lineEditCylinders->setEnabled(true);
    ui->lineEditHeads->setEnabled(true);
    ui->lineEditSectors->setEnabled(true);
    ui->lineEditSize->setEnabled(true);
    ui->comboBoxType->setEnabled(true);
    fileReady_ = true;
    updateOkButton();
}

uint32_t
HarddiskDialog::sectorSize() const
{
    if (existingImageDialog)
        return existingSectorSize_;

    const bool sasi256 = IS_ARCH(harddiskDialogMachine(), MACHINE_PC98) &&
                         (bus() == HDD_BUS_SASI) && (imageFormat() == IMG_FMT_HDI);
    return sasi256 ? 256u : 512u;
}

void
HarddiskDialog::updateSectorSizeOptions()
{
    if (existingImageDialog)
        return;

    /* Native image sector size is fixed by the interface on SASI (256-byte
       blocks on PC-9801-27) and on 512-byte ATA/IDE hardware (Ap2/An BIOS
       256-byte emulation runs on 512-byte physical drives, so new images for
       it stay 512). Other interfaces, including SCSI, use 512-byte sectors;
       non-PC-98 machines stay at 512 bytes. */
    const bool pc98    = IS_ARCH(harddiskDialogMachine(), MACHINE_PC98);
    const bool hdi     = (imageFormat() == IMG_FMT_HDI);
    const bool sasi256 = pc98 && hdi && (bus() == HDD_BUS_SASI);

    ui->lineEditSectorSize->setText(QString::number(sasi256 ? 256u : 512u));
    ui->lineEditSectorSize->setEnabled(false);

    if (!pc98)
        ui->lineEditSectorSize->setToolTip(tr("256-byte sector images are only offered on PC-98 machines"));
    else if (sasi256)
        ui->lineEditSectorSize->setToolTip(tr("PC-9801-27 uses 256-byte sectors for SASI hard disks"));
    else
        ui->lineEditSectorSize->setToolTip(tr("Image creation on this interface uses 512-byte sectors"));
}

void
HarddiskDialog::recalcSize()
{
    if (disallowSizeModifications || (!existingImageDialog && isDifferencingFormat(imageFormat())))
        return;
    const uint32_t sector_size = sectorSize();
    const uint64_t size = static_cast<uint64_t>(cylinders_) * heads_ * sectors_ * sector_size;
    /* SASI drive geometries are just below their nominal size in MiB;
     * truncating 5 MB to "4 MB" makes the selected class misleading. */
    const bool sasi256 = IS_ARCH(harddiskDialogMachine(), MACHINE_PC98) &&
                         (bus() == HDD_BUS_SASI) && (existingImageDialog || imageFormat() == IMG_FMT_HDI) &&
                         (sector_size == 256u);
    const uint64_t shownMiB = sasi256
        ? (size + 0xfffffu) >> 20
        : size >> 20;
    ui->lineEditSize->setText(QString::number(shownMiB));
}

bool
HarddiskDialog::checkAndAdjustSectors()
{
    if (sectors_ > max_sectors) {
        sectors_ = max_sectors;
        ui->lineEditSectors->setText(QString::number(max_sectors));
        recalcSize();
        recalcSelection();
        return false;
    }
    return true;
}

bool
HarddiskDialog::checkAndAdjustHeads()
{
    if (heads_ > max_heads) {
        heads_ = max_heads;
        ui->lineEditHeads->setText(QString::number(max_heads));
        recalcSize();
        recalcSelection();
        return false;
    }
    return true;
}

bool
HarddiskDialog::checkAndAdjustCylinders()
{
    if (cylinders_ > max_cylinders) {
        cylinders_ = max_cylinders;
        ui->lineEditCylinders->setText(QString::number(max_cylinders));
        recalcSize();
        recalcSelection();
        return false;
    }
    return true;
}

void
HarddiskDialog::on_comboBoxBus_currentIndexChanged(int index)
{
    int chanIdx = 0;
    if (index < 0) {
        return;
    }

    switch (ui->comboBoxBus->currentData().toInt()) {
        case HDD_BUS_DISABLED:
        default:
            max_sectors = max_heads = max_cylinders = 0;
            break;
        case HDD_BUS_MFM:
            max_sectors   = 26; /* 17 for MFM, 26 for RLL. */
            max_heads     = 15;
            max_cylinders = 2047;
            break;
        case HDD_BUS_SASI:
            if (existingImageDialog) {
                /* Existing SASI attachments may be 256-byte images with
                 * alternate cylinders (up to 665) or 512-byte HDI/NHD images
                 * that may need SASI conversion. */
                max_sectors   = 255;
                max_heads     = 255;
                max_cylinders = 266305;
            } else if (!IS_ARCH(harddiskDialogMachine(), MACHINE_PC98)) {
                /* Non-PC-98 SASI (e.g. Mindset): 512-byte sectors, 17 to the track. Start with
                 * the 10 MB drive, the smallest its cartridge knows. */
                max_sectors   = 17;
                max_heads     = 8;
                max_cylinders = 1024;
                cylinders_    = 306;
                heads_        = 4;
                sectors_      = 17;
                ui->lineEditCylinders->setText(QString::number(cylinders_));
                ui->lineEditHeads->setText(QString::number(heads_));
                ui->lineEditSectors->setText(QString::number(sectors_));
                recalcSelection();
            } else {
                max_sectors   = 33;
                max_heads     = 8;
                max_cylinders = 665;
                /* Start new PC-9801-27 media with its 5 MB user geometry.
                 * A SASI HDI stores 256-byte sectors and travels between
                 * emulators without a private 512-byte translation. */
                ui->comboBoxType->setCurrentIndex(HDD_TABLE_COUNT);
                cylinders_ = 153;
                heads_     = 4;
                sectors_   = 33;
                ui->lineEditCylinders->setText(QString::number(cylinders_));
                ui->lineEditHeads->setText(QString::number(heads_));
                ui->lineEditSectors->setText(QString::number(sectors_));
                if (imageFormat() == DEFAULT_DISK_FORMAT) {
                    setImageFormat(IMG_FMT_HDI);
                    /* Remember this after the format change clears it. */
                    restoreDefaultFormatAfterSasi = true;
                }
            }
            break;
        case HDD_BUS_XTA:
            max_sectors   = 63;
            max_heads     = 16;
            max_cylinders = 1023;
            break;
        case HDD_BUS_ESDI:
            max_sectors   = 99; /* ESDI drives usually had 32 to 43 sectors per track. */
            max_heads     = 16;
            max_cylinders = 266305;
            break;
        case HDD_BUS_IDE:
        case HDD_BUS_LPT:
        case HDD_BUS_VIRTIO:
            max_sectors   = 255;
            max_heads     = 255;
            max_cylinders = 266305;
            break;
        case HDD_BUS_ATAPI:
        case HDD_BUS_SCSI:
            max_sectors   = 255;
            max_heads     = 255;
            max_cylinders = 266305;
            break;
    }

    checkAndAdjustCylinders();
    checkAndAdjustHeads();
    checkAndAdjustSectors();

    if (!existingImageDialog) {
        updateSectorSizeOptions();
        if (bus() != HDD_BUS_SASI && restoreDefaultFormatAfterSasi)
            setImageFormat(DEFAULT_DISK_FORMAT);
        else
            recalcSize();
    }

    if (ui->lineEditCylinders->validator() != nullptr) {
        delete ui->lineEditCylinders->validator();
    }
    if (ui->lineEditHeads->validator() != nullptr) {
        delete ui->lineEditHeads->validator();
    }
    if (ui->lineEditSectors->validator() != nullptr) {
        delete ui->lineEditSectors->validator();
    }

    ui->lineEditCylinders->setValidator(new QIntValidator(1, max_cylinders, this));
    ui->lineEditHeads->setValidator(new QIntValidator(1, max_heads, this));
    ui->lineEditSectors->setValidator(new QIntValidator(1, max_sectors, this));

    {
        const QSignalBlocker blocker(ui->comboBoxChannel);
        Harddrives::populateBusChannels(ui->comboBoxChannel->model(), ui->comboBoxBus->currentData().toInt(), Harddrives::busTrackClass, Harddrives::LptBridgesHdd);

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
            case HDD_BUS_VIRTIO:
                chanIdx = (Harddrives::busTrackClass->next_free_virtio_unit());
                break;
            case HDD_BUS_LPT:
                /* The port's first entry: the OnSpec 90c26. */
                chanIdx = (Harddrives::busTrackClass->next_free_lpt_port());
                if (chanIdx != 0xFF)
                    chanIdx *= HDD_LPT_BRIDGES;
                break;
        }

        if (chanIdx == CHANNEL_NONE)
            chanIdx = -1;
        ui->comboBoxChannel->setCurrentIndex(chanIdx);
    }

    refreshSpeeds();
    /* The user can choose the image before choosing its bus. */
    sasiBlocked_ = false;
    if (existingImageDialog && fileReady_ && bus() == HDD_BUS_SASI)
        onExistingFileSelected(fileName(), true);
    updateOkButton();
}

void
HarddiskDialog::updateOkButton()
{
    const int  idx    = ui->comboBoxChannel->currentIndex();
    const bool chanOk = (idx >= 0) &&
                        ui->comboBoxChannel->model()->index(idx, 0).flags().testFlag(Qt::ItemIsEnabled);
    ui->buttonBox->button(QDialogButtonBox::Ok)->setEnabled(fileReady_ && !sasiBlocked_ && chanOk);
}

void
HarddiskDialog::refreshSpeeds()
{
    const QSignalBlocker blocker(ui->comboBoxSpeed);
    const uint32_t       prevSpeed = ui->comboBoxSpeed->currentData(Qt::UserRole).toUInt();
    const int            curChan   = (ui->comboBoxChannel->currentIndex() >= 0) ? static_cast<int>(channel()) : -1;

    Harddrives::populateSpeeds(ui->comboBoxSpeed->model(), scSpeed, bus(), curChan);

    /* Start with a NEC drive on a NEC PC-98 card, and keep what the user
       chooses after that. */
    const bool necCard = (bus() == HDD_BUS_SCSI) &&
                         hdd_scsi_controller_prefers_nec_scsi1(Harddrives::scsiBusOwnerInternalName(curChan));
    uint32_t   speed   = prevSpeed;
    if (necCard != necCard_)
        speed = necCard ? static_cast<uint32_t>(hdd_preset_default_nec_scsi1()) : 0;
    necCard_ = necCard;

    auto *model = ui->comboBoxSpeed->model();
    auto  match = model->match(model->index(0, 0), Qt::UserRole, speed);
    ui->comboBoxSpeed->setCurrentIndex(match.isEmpty() ? 0 : match.first().row());
}

void
HarddiskDialog::on_comboBoxChannel_currentIndexChanged(int index)
{
    updateOkButton();
    if (index < 0)
        return;

    refreshSpeeds();
}

void
HarddiskDialog::on_lineEditSize_textEdited(const QString &text)
{
    disallowSizeModifications = true;
    uint32_t size             = text.toUInt();
    if (!existingImageDialog && IS_ARCH(harddiskDialogMachine(), MACHINE_PC98) &&
        bus() == HDD_BUS_SASI && imageFormat() == IMG_FMT_HDI) {
        /* The board BIOS offers clean 5/10/15/20/30/40 MB user geometries.
         * Keep a newly made SASI HDI on one of them instead of calculating
         * a PC/AT CHS. */
        if (size <= 5) {
            cylinders_ = 153u;
            heads_     = 4u;
        } else if (size <= 10) {
            cylinders_ = 310u;
            heads_     = 4u;
        } else if (size <= 15) {
            cylinders_ = 310u;
            heads_     = 6u;
        } else if (size <= 20) {
            cylinders_ = 310u;
            heads_     = 8u;
        } else if (size <= 30) {
            cylinders_ = 615u;
            heads_     = 6u;
        } else {
            cylinders_ = 615u;
            heads_     = 8u;
        }
        sectors_ = 33u;
    } else {
        /* hdd_image_calc_chs() works in 512-byte sectors. */
        const uint64_t target_size = (sectorSize() == 256u) ? ((uint64_t) size * 2u) : (uint64_t) size;
        const uint32_t chs_size    = (target_size > 0xffffffffULL) ? 0xffffffffu : (uint32_t) target_size;
        hdd_image_calc_chs(&cylinders_, &heads_, &sectors_, chs_size);
    }
    ui->lineEditCylinders->setText(QString::number(cylinders_));
    ui->lineEditHeads->setText(QString::number(heads_));
    ui->lineEditSectors->setText(QString::number(sectors_));
    recalcSelection();

    checkAndAdjustCylinders();
    checkAndAdjustHeads();
    checkAndAdjustSectors();

    disallowSizeModifications = false;
}

void
HarddiskDialog::on_lineEditCylinders_textEdited(const QString &text)
{
    cylinders_ = text.toUInt();
    if (checkAndAdjustCylinders()) {
        recalcSize();
        recalcSelection();
    }
}

void
HarddiskDialog::on_lineEditHeads_textEdited(const QString &text)
{
    heads_ = text.toUInt();
    if (checkAndAdjustHeads()) {
        recalcSize();
        recalcSelection();
    }
}

void
HarddiskDialog::on_lineEditSectors_textEdited(const QString &text)
{
    sectors_ = text.toUInt();
    if (checkAndAdjustSectors()) {
        recalcSize();
        recalcSelection();
    }
}

void
HarddiskDialog::on_comboBoxType_currentIndexChanged(int index)
{
    if (index < 0) {
        return;
    }

    if ((index != HDD_TABLE_COUNT) && (index != HDD_TABLE_COUNT + 1)) {
        cylinders_ = hdd_table[index][0];
        heads_     = hdd_table[index][1];
        sectors_   = hdd_table[index][2];
        ui->lineEditCylinders->setText(QString::number(cylinders_));
        ui->lineEditHeads->setText(QString::number(heads_));
        ui->lineEditSectors->setText(QString::number(sectors_));
        recalcSize();
    } else if (index == HDD_TABLE_COUNT + 1) {
        heads_   = 16;
        sectors_ = 63;
        ui->lineEditHeads->setText(QString::number(heads_));
        ui->lineEditSectors->setText(QString::number(sectors_));
        recalcSize();
    }

    checkAndAdjustCylinders();
    checkAndAdjustHeads();
    checkAndAdjustSectors();
}

void
HarddiskDialog::on_comboBoxSpeed_currentIndexChanged(int index)
{
    if (existingImageDialog || (index < 0)) {
        return;
    }

    const int      preset = ui->comboBoxSpeed->itemData(index).toInt();
    const uint32_t tracks = hdd_preset_get_tracks(preset);
    if (!tracks)
        return;

    cylinders_ = tracks;
    heads_     = hdd_preset_get_hpc(preset);
    sectors_   = hdd_preset_get_spt(preset);

    ui->lineEditCylinders->setText(QString::number(cylinders_));
    ui->lineEditHeads->setText(QString::number(heads_));
    ui->lineEditSectors->setText(QString::number(sectors_));
    recalcSize();

    checkAndAdjustCylinders();
    checkAndAdjustHeads();
    checkAndAdjustSectors();
    recalcSelection();
}

void
HarddiskDialog::accept()
{
    if (!ui->buttonBox->button(QDialogButtonBox::Ok)->isEnabled() || fileName().isEmpty())
        return;
    if (ui->fileField->createFile())
        onCreateNewFile();
    else
        setResult(QDialog::Accepted);
    QDialog::done(result());
}
