/*
 * 86Box    Qt drive lists and per-drive properties.
 *
 *          This file is part of the 86Box distribution.
 *          SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <algorithm>
#include <cstdint>

#include "qt_settings_completer.hpp"
#include "qt_harddrive_common.hpp"
#include <QCoreApplication>

extern "C" {
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/hdd.h>
#include <86box/device.h>
#include <86box/scsi.h>
#include <86box/pcmcia.h>
#include <86box/cdrom.h>
#include <86box/scsi_device.h>
#include <86box/scsi_tape.h>
#include <86box/lpt.h>
#include <86box/hdc.h>
#include <86box/fdc_ext.h>
#include <86box/hdc_ide.h>
#include <86box/sound.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/usb.h>
#include <86box/thread.h>
#include <86box/network.h>
}

#include "qt_settings.hpp"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QComboBox>
#include <QCheckBox>
#include <QScrollBar>
#include <QTimer>
#include <QStandardItemModel>
#include <QCompleter>
#include <QDialog>
#include <QLineEdit>
#include <QDialogButtonBox>
#include <QSignalBlocker>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QEvent>
#include <QWindow>

#include "qt_drive_list.hpp"
#include "qt_drivetreeview.hpp"

static QIcon
driveIcon(int device)
{
    switch (device) {
        case DEV_HDD:   return QIcon(":/settings/qt/icons/hard_disk.ico");
        case DEV_FDD:   return QIcon(":/settings/qt/icons/floppy_35.ico");
        case DEV_CDROM: return QIcon(":/settings/qt/icons/cdrom.ico");
        case DEV_RDISK: return QIcon(":/settings/qt/icons/rdisk.ico");
        case DEV_TAPE:  return QIcon(":/settings/qt/icons/tape.ico");
        case DEV_MO:    return QIcon(":/settings/qt/icons/mo.ico");
        case DEV_MD:    return QIcon(":/settings/qt/icons/md.ico");
        default:        return {};
    }
}

static QString
propertiesTitle(int device)
{
    switch (device) {
        case DEV_HDD:   return QCoreApplication::translate("DriveList", "Hard disk properties");
        case DEV_FDD:   return QCoreApplication::translate("DriveList", "Floppy drive properties");
        case DEV_CDROM: return QCoreApplication::translate("DriveList", "CD-ROM drive properties");
        case DEV_RDISK: return QCoreApplication::translate("DriveList", "Removable disk drive properties");
        case DEV_TAPE:  return QCoreApplication::translate("DriveList", "Tape drive properties");
        case DEV_MO:    return QCoreApplication::translate("DriveList", "Magneto-optical drive properties");
        case DEV_MD:    return QCoreApplication::translate("DriveList", "MD DATA drive properties");
        default:        return {};
    }
}

// A QWidget's QWindow is not moved with it when the widget is adopted by a
// different top-level window. A combo box popup that was opened before the
// reparent therefore stays transient for the old window and can be covered by
// the modal dialog. Qt does not update this for popups in all supported
// versions (see QTBUG-127641), so redirect existing popup windows explicitly.
static void
reparentChildWindows(QWidget *widget, QWindow *parentWindow)
{
    if (parentWindow == nullptr)
        return;

    auto widgets = widget->findChildren<QWidget *>();
    widgets.prepend(widget);
    for (QWidget *child : widgets) {
        QWindow *window = child->windowHandle();
        if ((window != nullptr) && (window != parentWindow) && (child->windowFlags() & Qt::Window)) {
            window->setTransientParent(parentWindow);
            window->setParent(nullptr);
        }
    }
}

void
Harddrives::setupDriveView(DriveTreeView *view, QWidget *controls, QHBoxLayout *actions, QPushButton *remove,
                           Snapshot snapshot, int device)
{
    view->setDevice(device);
    auto *page       = view->parentWidget();
    auto *properties = new QPushButton(QCoreApplication::translate("DriveList", "&Properties"), page);
    properties->setObjectName("driveProperties");
    actions->addWidget(properties);
    controls->hide();

    auto edit = [view, page, controls, snapshot, device] {
        const auto idx = view->currentDrive();
        if (!idx.isValid())
            return;

        // Editors normally update the pending configuration as each field changes.
        // Keep a transaction for Cancel, including channel reservations and audio.
        auto *model = view->driveModel();
        // Regrouping moves the row but keeps the same standard items.
        auto      *anchor   = model->itemFromIndex(idx);
        const int  slot     = idx.data(DriveTreeView::DataSlot).toInt();
        const auto tracking = *busTrackClass;
        const auto restore  = snapshot ? snapshot(slot) : Rollback();
        QVector<QMap<int, QVariant>> values;
        for (int i = 0; i < model->columnCount(); ++i)
            values.append(model->itemData(idx.siblingAtColumn(i)));

        QDialog dialog(page);
        dialog.setWindowTitle(propertiesTitle(device));
        dialog.setWindowIcon(idx.data(Qt::DecorationRole).value<QIcon>());
        auto *form = new QVBoxLayout(&dialog);
        form->addWidget(controls);
        controls->show();
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form->addWidget(buttons);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        dialog.resize(qMax(dialog.sizeHint().width(), view->fontMetrics().horizontalAdvance(QLatin1Char('M')) * 38),
                      dialog.sizeHint().height());
        // Create the dialog's window first so existing child popups can be
        // made transient for it before entering the modal event loop.
        dialog.winId();
        reparentChildWindows(controls, dialog.windowHandle());
        const int result = dialog.exec();
        controls->hide();
        controls->setParent(page);
        reparentChildWindows(controls, page->window()->windowHandle());
        if (result != QDialog::Accepted) {
            for (int i = 0; i < values.size(); ++i) {
                const auto cell = anchor->index().siblingAtColumn(i);
                const auto now  = model->itemData(cell);
                for (auto it = now.cbegin(); it != now.cend(); ++it)
                    if (!values[i].contains(it.key()))
                        model->setData(cell, QVariant(), it.key());
                model->setItemData(cell, values[i]);
            }
            *busTrackClass = tracking;
            view->regroup();
            if (restore)
                restore();
        }
        view->setFocus();
    };
    QObject::connect(properties, &QPushButton::clicked, view, edit);
    QObject::connect(view, &DriveTreeView::driveActivated, view, edit);
    auto update = [view, remove, properties] {
        const auto idx = view->currentDrive();
        remove->setEnabled(idx.isValid());
        properties->setEnabled(idx.isValid());
    };
    QObject::connect(view, &DriveTreeView::currentDriveChanged, remove, update);
    update();
}

Harddrives::DriveList::DriveList(DriveTreeView *view, QWidget *controls, const QString &title, int device, int count,
                                 QComboBox *buses, Types types, Apply apply)
    : QObject(view)
    , view(view)
    , title(title)
    , device(device)
    , count(count)
    , buses(buses)
    , types(types)
    , apply(apply)
{
    auto *page    = view->parentWidget();
    auto *actions = new QHBoxLayout;
    create        = new QPushButton(QCoreApplication::translate("DriveList", "&Add…"), page);
    erase         = new QPushButton(QCoreApplication::translate("DriveList", "&Remove"), page);
    create->setObjectName("new" + view->objectName().mid(8));
    erase->setObjectName("remove" + view->objectName().mid(8));
    actions->addWidget(create);
    actions->addWidget(erase);
    actions->addStretch();
    static_cast<QVBoxLayout *>(page->layout())->addLayout(actions);
    connect(create, &QPushButton::clicked, this, &DriveList::add);
    connect(erase, &QPushButton::clicked, this, &DriveList::remove);
    setupDriveView(view, controls, actions, erase, [this](int slot) -> Rollback {
        const auto undo = snapshot ? snapshot(slot) : Rollback();
        return [this, undo] {
            if (undo)
                undo();
            this->view->refreshCurrent();
            if (changed)
                changed();
        };
    }, device);

    if (buses)
        buses->removeItem(buses->findData(0));
    view->regroup();
    const auto all = view->drives();
    if (!all.isEmpty())
        view->setCurrentDrive(all.first());
    refresh();
}

void
Harddrives::DriveList::refresh(bool editable)
{
    const int drives = view->drives().size();

    create->setVisible(editable);
    erase->setVisible(editable);
    create->setEnabled(drives < count);
    erase->setEnabled(view->currentDrive().isValid());
    auto *model = view->model();
    auto      *header = view->header();
    const int  last   = header->logicalIndex(header->count() - 1);
    for (int i = 0; i < model->columnCount(); ++i) {
        /* The last column fills the rest; widening it would scroll the list. */
        if ((header->sectionResizeMode(i) != QHeaderView::Interactive) || (header->stretchLastSection() && (i == last)))
            continue;
        view->resizeColumnToContents(i);
        view->setColumnWidth(i, view->columnWidth(i) + view->fontMetrics().horizontalAdvance("MM"));
    }
}

void
Harddrives::DriveList::track(const QModelIndex &idx, bool active)
{
    const int bus     = idx.data(DriveTreeView::DataBus).toInt();
    int       channel = idx.data(DriveTreeView::DataChannel).toInt();
    if (bus == HDD_BUS_LPT && channel != CHANNEL_NONE)
        channel &= 3;
    if (channel != CHANNEL_NONE)
        busTrackClass->device_track(active, device, bus, channel);
}

void
Harddrives::DriveList::remove()
{
    const auto idx = view->currentDrive();
    if (!idx.isValid())
        return;
    track(idx, false);
    view->removeDrive(idx);
    if (changed)
        changed();
    refresh();
    view->setFocus();
}

static bool
singleDeviceBus(int bus)
{
    return bus == CDROM_BUS_PHILIPS || bus == CDROM_BUS_MITSUMI ||
           bus == CDROM_BUS_SONY || bus == CDROM_BUS_CM100;
}

bool
Harddrives::selectFreeChannel(QComboBox *channels, int bus)
{
    if (singleDeviceBus(bus))
        return busTrackClass->busChannelsInUse(bus).isEmpty();
    for (int i = 0; i < channels->count(); ++i) {
        if (channels->model()->index(i, 0).flags().testFlag(Qt::ItemIsEnabled)) {
            channels->setCurrentIndex(i);
            return true;
        }
    }
    channels->setCurrentIndex(-1);
    return false;
}

void
Harddrives::DriveList::add()
{
    if (view->freeSlot(count) < 0)
        return;

    QDialog dialog(view);
    dialog.setWindowTitle(title);
    dialog.setWindowIcon(driveIcon(device));
    auto *form = new QFormLayout(&dialog);
    auto *bus = new QComboBox(&dialog);
    auto *channel = new QComboBox(&dialog);
    auto *type = new QComboBox(&dialog);
    if (buses) {
        for (int i = 0; i < buses->count(); ++i)
            bus->addItem(buses->itemText(i), buses->itemData(i));
    } else {
        /* Floppy drives are only ever on the FDC. */
        bus->addItem(QStringLiteral("FDC"), TAPE_BUS_FDC);
        bus->setEnabled(false);
    }
    form->addRow(QCoreApplication::translate("DriveList", "Bus:"), bus);
    form->addRow(QCoreApplication::translate("DriveList", "Channel:"), channel);
    form->addRow(QCoreApplication::translate("DriveList", "Type:"), type);
    for (auto *box : {channel, type}) {
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(32);
        widenPopup(box);
    }
    type->setEditable(true);
    type->setInsertPolicy(QComboBox::NoInsert);
    type->completer()->setFilterMode(Qt::MatchContains);
    type->completer()->setCompletionMode(QCompleter::PopupCompletion);
    type->lineEdit()->setClearButtonEnabled(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QCoreApplication::translate("DriveList", "&Add"));
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    const int bridges = device == DEV_CDROM ? LptBridgesCdrom : device == DEV_RDISK ? LptBridgesHdd : LptBridgesNone;
    auto refreshChannels = [&] {
        if (!restrictChannels || bus->currentData().toInt() != HDD_BUS_LPT || type->currentIndex() < 0)
            return;
        const int port = channel->currentData().toInt();
        populateBusChannels(channel->model(), HDD_BUS_LPT, busTrackClass, bridges);
        const int previous = channel->findData(port);
        if (previous >= 0 && channel->model()->index(previous, 0).flags().testFlag(Qt::ItemIsEnabled))
            channel->setCurrentIndex(previous);
        else
            selectFreeChannel(channel, HDD_BUS_LPT);
        if (channel->currentIndex() >= 0)
            restrictChannels(channel, HDD_BUS_LPT, type->currentData().toInt());
    };
    auto selectedType = [type] {
        // Several revisions of a drive can share a display name.
        if (type->currentIndex() >= 0 && type->itemText(type->currentIndex()) == type->currentText())
            return type->currentIndex();
        return type->findText(type->currentText(), Qt::MatchFixedString);
    };
    auto validate = [&] {
        const int match = selectedType();
        buttons->button(QDialogButtonBox::Ok)->setEnabled(channel->currentData().isValid() && match >= 0);
    };
    auto update = [&] {
        const int id = bus->currentData().toInt();
        const bool single = singleDeviceBus(id);
        const QSignalBlocker populating(type);
        type->clear();
        types(*type, id);
        populateBusChannels(channel->model(), id, busTrackClass, bridges);
        /* On the floppy page the channel is the drive line, which is the slot. */
        if (!buses)
            channel->model()->removeRows(count, qMax(0, channel->count() - count));
        const bool available = selectFreeChannel(channel, id);
        if (available)
            refreshChannels();
        if (single || !available) {
            channel->clear();
            const auto text = available ? QCoreApplication::translate("DriveList", "Default")
                                        : QCoreApplication::translate("DriveList", "No free channels");
            channel->addItem(text, available ? QVariant(0) : QVariant());
        }
        channel->setEnabled(available && !single);
        type->setEnabled(available && type->count() > 1);
        validate();
    };
    connect(bus, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, update);
    connect(type, &QComboBox::editTextChanged, &dialog, validate);
    connect(type, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshChannels);
    connect(channel, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, validate);
    update();
    // Start with a usable bus even when the first controller is missing or full.
    for (int i = 1; i < bus->count() && !buttons->button(QDialogButtonBox::Ok)->isEnabled(); ++i)
        bus->setCurrentIndex(i);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const int match = selectedType();
    if (match < 0 || !channel->currentData().isValid())
        return;
    const int slot = buses ? view->freeSlot(count) : channel->currentData().toInt();
    if ((slot < 0) || view->driveInSlot(slot).isValid())
        return;
    auto *item = view->driveModel()->itemFromIndex(view->addDrive(slot));
    apply(item->index(), bus->currentData().toInt(), channel->currentData().toInt(), type->itemData(match).toInt());
    track(item->index(), true);
    view->regroup();
    view->setCurrentDrive(item->index());
    if (changed)
        changed();
    refresh();
    view->scrollTo(item->index());
    view->setFocus();
}
