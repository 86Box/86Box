/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          QCOW2 hard disk tools: persistent dirty bitmaps (add, remove,
 *          enable, disable, clear, merge) and merging a disk into its
 *          parent image.
 *
 *          The operations work on the image the machine has open, with
 *          the CPU thread parked so that no guest request runs meanwhile.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#include "qt_qcow2dialogs.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

extern "C" {
#include <86box/86box.h>
#include <86box/config.h>
#include <86box/hdc_ide.h>
#include <86box/hdd.h>
#include <86box/qcow2.h>
#include <86box/runctl.h>
}

namespace {

/* Runs an operation on a loaded disk's image with the CPU thread parked.
   Parking it does not stop an IDE read that it handed to the channel's
   read thread: that read may still be inside the image, whose file
   position, caches and buffers are not shared safely, so it is waited for
   (its result is dropped; the CPU thread reads again when it needs it).
   The image is looked up only then, in case it went away meanwhile. */
template <typename F>
int
withImage(int hddId, F operation)
{
    runctl_sync_pause();
    ide_wait_for_async_reads();

    qcow2_t  *q      = hdd_image_get_qcow2(static_cast<uint8_t>(hddId));
    const int result = q ? operation(q) : QCOW2_ERR_INVALID_PARAM;

    runctl_sync_resume();
    return result;
}

}

void
qcow2MergeIntoParent(int id, QWidget *parent)
{
    qcow2_t *q = hdd_image_get_qcow2(static_cast<uint8_t>(id));
    if (!q || !qcow2_get_backing_path(q))
        return;

    const QString parentPath = QString::fromUtf8(qcow2_get_backing_path(q));
    if (QMessageBox::warning(parent, QObject::tr("Merge into parent image"),
                             QObject::tr("Everything written to hard disk %1 goes into its parent image:\n%2\n\n"
                                         "Other disk images made on top of that parent will no longer read correctly. "
                                         "Hard disk %1 keeps reading the same data. Continue?")
                                 .arg(id + 1)
                                 .arg(parentPath),
                             QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
        != QMessageBox::Yes)
        return;

    const int result = withImage(id, [](qcow2_t *image) { return qcow2_commit(image); });
    if (result == QCOW2_OK)
        QMessageBox::information(parent, QObject::tr("Merge into parent image"), QObject::tr("The disk was merged into its parent image."));
    else
        QMessageBox::critical(parent, QObject::tr("Merge into parent image"), QString::fromUtf8(qcow2_strerror(result)));
}

/* Bitmaps. */

Qcow2BitmapDialog::Qcow2BitmapDialog(int id, QWidget *parent)
    : QDialog(parent)
    , hddId(id)
{
    setWindowTitle(tr("Bitmaps of hard disk %1: %2").arg(id + 1).arg(QFileInfo(QString::fromUtf8(hdd[id].fn)).fileName()));
    resize(600, 320);

    table = new QTableWidget(0, 4, this);
    table->setHorizontalHeaderLabels({ tr("Name"), tr("Granularity"), tr("State"), tr("Marked as written") });
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setStretchLastSection(true);

    auto *addButton = new QPushButton(tr("&Add…"), this);
    removeButton    = new QPushButton(tr("&Remove"), this);
    toggleButton    = new QPushButton(tr("&Disable"), this);
    clearButton     = new QPushButton(tr("C&lear"), this);
    mergeButton     = new QPushButton(tr("&Merge into…"), this);
    auto *buttons   = new QDialogButtonBox(QDialogButtonBox::Close, this);

    auto *row = new QHBoxLayout;
    for (auto *b : { addButton, removeButton, toggleButton, clearButton, mergeButton })
        row->addWidget(b);
    row->addStretch(1);
    row->addWidget(buttons);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(table);
    layout->addLayout(row);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(table, &QTableWidget::itemSelectionChanged, this, [this] {
        const int row = table->currentRow();
        const bool selected = !table->selectedItems().isEmpty();
        removeButton->setEnabled(selected);
        toggleButton->setEnabled(selected);
        clearButton->setEnabled(selected);
        mergeButton->setEnabled(selected && (table->rowCount() > 1));
        if (selected && (row >= 0))
            toggleButton->setText(table->item(row, 2)->data(Qt::UserRole).toBool() ? tr("&Disable") : tr("&Enable"));
    });

    connect(addButton, &QPushButton::clicked, this, [this] {
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Add bitmap"));
        auto *form        = new QFormLayout(&dialog);
        auto *name        = new QLineEdit(&dialog);
        auto *granularity = new QComboBox(&dialog);
        auto *enabled     = new QCheckBox(tr("Record writes from now on"), &dialog);
        auto *box         = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        granularity->addItem(tr("Cluster size"), 0);
        for (uint64_t g = 4096; g <= (64u << 20); g <<= 1)
            granularity->addItem((g >= (1u << 20)) ? tr("%1 MiB").arg(g >> 20) : tr("%1 KiB").arg(g >> 10), QVariant::fromValue<qulonglong>(g));
        enabled->setChecked(true);
        form->addRow(tr("Name:"), name);
        form->addRow(tr("Granularity:"), granularity);
        form->addRow(enabled);
        form->addRow(box);
        connect(box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if ((dialog.exec() != QDialog::Accepted) || name->text().isEmpty())
            return;
        const QByteArray utf8 = name->text().toUtf8();
        const uint64_t   g    = granularity->currentData().toULongLong();
        const int        on   = enabled->isChecked() ? 1 : 0;
        report(withImage(hddId, [&](qcow2_t *q) { return qcow2_bitmap_add(q, utf8.constData(), g, on); }));
        refresh();
    });

    connect(removeButton, &QPushButton::clicked, this, [this] {
        const QByteArray name = selectedName().toUtf8();
        if (name.isEmpty() || (QMessageBox::question(this, tr("Remove bitmap"), tr("Remove bitmap \"%1\"?").arg(selectedName())) != QMessageBox::Yes))
            return;
        report(withImage(hddId, [&](qcow2_t *q) { return qcow2_bitmap_remove(q, name.constData()); }));
        refresh();
    });

    connect(toggleButton, &QPushButton::clicked, this, [this] {
        const QByteArray name = selectedName().toUtf8();
        const int        on   = table->item(table->currentRow(), 2)->data(Qt::UserRole).toBool() ? 0 : 1;
        report(withImage(hddId, [&](qcow2_t *q) { return qcow2_bitmap_enable(q, name.constData(), on); }));
        refresh();
    });

    connect(clearButton, &QPushButton::clicked, this, [this] {
        const QByteArray name = selectedName().toUtf8();
        if (QMessageBox::question(this, tr("Clear bitmap"),
                                  tr("Clear bitmap \"%1\"? It then records only writes from now on.").arg(selectedName()))
            != QMessageBox::Yes)
            return;
        report(withImage(hddId, [&](qcow2_t *q) { return qcow2_bitmap_clear(q, name.constData()); }));
        refresh();
    });

    connect(mergeButton, &QPushButton::clicked, this, [this] {
        QStringList others;
        for (int i = 0; i < table->rowCount(); i++) {
            if (i != table->currentRow())
                others << table->item(i, 0)->text();
        }
        bool          ok     = false;
        const QString target = QInputDialog::getItem(this, tr("Merge bitmap"),
                                                     tr("Add the bits of \"%1\" to:").arg(selectedName()), others, 0, false, &ok);
        if (!ok)
            return;
        const QByteArray source = selectedName().toUtf8();
        const QByteArray into   = target.toUtf8();
        report(withImage(hddId, [&](qcow2_t *q) { return qcow2_bitmap_merge(q, into.constData(), source.constData()); }));
        refresh();
    });

    const bool usable = hdd_image_get_qcow2(static_cast<uint8_t>(id)) && !hdd_image_is_read_only(static_cast<uint8_t>(id));
    addButton->setEnabled(usable);
    refresh();
}

QString
Qcow2BitmapDialog::selectedName() const
{
    const int row = table->currentRow();
    return ((row >= 0) && !table->selectedItems().isEmpty()) ? table->item(row, 0)->text() : QString();
}

void
Qcow2BitmapDialog::refresh()
{
    table->setRowCount(0);
    withImage(hddId, [this](qcow2_t *q) {
        const int count = qcow2_bitmap_count(q);
        for (int i = 0; i < count; i++) {
            qcow2_bitmap_info_t info;
            if (qcow2_bitmap_get(q, i, &info) != QCOW2_OK)
                continue;
            QString state = info.foreign ? tr("Not understood (kept)") : info.in_use ? tr("Inconsistent") : info.enabled ? tr("Recording") : tr("Disabled");
            const QString granularity = (info.granularity >= (1u << 20)) ? tr("%1 MiB").arg(info.granularity >> 20) : tr("%1 KiB").arg(info.granularity >> 10);
            const QString dirty = (info.dirty_bytes == UINT64_MAX) ? tr("Unknown") : tr("%1 MiB").arg(QString::number(static_cast<double>(info.dirty_bytes) / (1 << 20), 'f', 1));
            table->insertRow(i);
            table->setItem(i, 0, new QTableWidgetItem(QString::fromUtf8(info.name)));
            table->setItem(i, 1, new QTableWidgetItem(granularity));
            auto *stateItem = new QTableWidgetItem(state);
            stateItem->setData(Qt::UserRole, info.enabled != 0);
            table->setItem(i, 2, stateItem);
            table->setItem(i, 3, new QTableWidgetItem(dirty));
        }
        return QCOW2_OK;
    });
    table->resizeColumnsToContents();
    for (auto *b : { removeButton, toggleButton, clearButton, mergeButton })
        b->setEnabled(false);
}

void
Qcow2BitmapDialog::report(int result)
{
    if (result == QCOW2_OK)
        return;
    QString why = QString::fromUtf8(qcow2_strerror(result));
    if (result == QCOW2_ERR_UNSUPPORTED)
        why = tr("This is not possible here: version 2 images have no bitmaps, bitmaps left inconsistent by another program can only "
                 "be removed, and while the image has bitmaps that 86Box does not understand, bitmaps can only be removed.");
    else if (result == QCOW2_ERR_EXISTS)
        why = tr("A bitmap of that name already exists.");
    QMessageBox::critical(this, tr("Bitmap operation failed"), why);
}
