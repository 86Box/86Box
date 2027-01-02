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
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QVector>
#include <QEvent>
#include <QWindow>

#include "qt_drive_catalog.hpp"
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
    if (device != DEV_HDD) {
        for (auto *combo : controls->findChildren<QComboBox *>()) {
            if (combo->objectName().endsWith(QStringLiteral("Type"))) {
                DriveCatalog::wrapGridComboWithBrowse(controls, combo, device, propertiesTitle(device));
                break;
            }
        }
    }
    controls->hide();

    auto edit = [view, page, controls, snapshot, device](QWidget *owner) {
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

        QDialog dialog(owner);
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
    QObject::connect(properties, &QPushButton::clicked, view, [view] { emit view->propertiesRequested(view); });
    QObject::connect(view, &DriveTreeView::propertiesRequested, view, edit);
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
    connect(create, &QPushButton::clicked, this, [this] { add(this->view); });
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

QIcon
Harddrives::DriveList::addIcon() const
{
    return driveIcon(device);
}

// IDE and ATAPI share the same two positions on each ribbon.
static bool
matchesBus(int requested, int bus)
{
    return requested < 0 || requested == bus || (requested == HDD_BUS_IDE && bus == HDD_BUS_ATAPI);
}

bool
Harddrives::DriveList::canAdd(int bus, int unit) const
{
    if (create->isHidden() || !create->isEnabled())
        return false;
    if (!buses)
        return bus == TAPE_BUS_FDC && unit >= 0 && unit < count;
    for (int i = 0; i < buses->count(); ++i)
        if (matchesBus(bus, buses->itemData(i).toInt()))
            return true;
    return false;
}

bool
Harddrives::DriveList::canRemove() const
{
    return !erase->isHidden();
}

void
Harddrives::DriveList::add(QWidget *owner, int requestedBus, int unit)
{
    if (view->freeSlot(count) < 0 || (requestedBus >= 0 && !canAdd(requestedBus, unit)))
        return;

    QDialog dialog(owner);
    dialog.setWindowTitle(title);
    dialog.setWindowIcon(driveIcon(device));
    dialog.resize(680, 460);

    auto *root    = new QVBoxLayout(&dialog);
    auto *busBar  = new QHBoxLayout;
    auto *bus     = new QComboBox(&dialog);
    auto *channel = new QComboBox(&dialog);
    if (buses) {
        for (int i = 0; i < buses->count(); ++i)
            if (matchesBus(requestedBus, buses->itemData(i).toInt()))
                bus->addItem(buses->itemText(i), buses->itemData(i));
        bus->setEnabled(bus->count() > 1);
    } else {
        /* Floppy drives are only ever on the FDC. */
        bus->addItem(QStringLiteral("FDC"), TAPE_BUS_FDC);
        bus->setEnabled(false);
    }
    channel->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    channel->setMinimumContentsLength(24);
    widenPopup(channel);
    busBar->addWidget(new QLabel(QCoreApplication::translate("DriveList", "Bus:"), &dialog));
    busBar->addWidget(bus, 1);
    busBar->addSpacing(8);
    busBar->addWidget(new QLabel(QCoreApplication::translate("DriveList", "Channel:"), &dialog));
    busBar->addWidget(channel, 1);
    root->addLayout(busBar);

    auto *filterBar = new QHBoxLayout;
    auto *search    = new QLineEdit(&dialog);
    search->setPlaceholderText(QCoreApplication::translate("DriveList", "Search drives, manufacturer, year…"));
    search->setClearButtonEnabled(true);
    auto *vendorFilter = new QComboBox(&dialog);
    auto *sortMode     = new QComboBox(&dialog);
    sortMode->addItem(QCoreApplication::translate("DriveList", "Sort: Drive (A–Z)"));
    sortMode->addItem(QCoreApplication::translate("DriveList", "Sort: Drive (Z–A)"));
    sortMode->addItem(QCoreApplication::translate("DriveList", "Sort: Manufacturer"));
    sortMode->addItem(QCoreApplication::translate("DriveList", "Sort: Year (oldest)"));
    sortMode->addItem(QCoreApplication::translate("DriveList", "Sort: Year (newest)"));
    filterBar->addWidget(search, 1);
    filterBar->addWidget(vendorFilter);
    filterBar->addWidget(sortMode);
    root->addLayout(filterBar);

    auto *list = new QTreeWidget(&dialog);
    list->setColumnCount(3);
    list->setHeaderLabels({
        QCoreApplication::translate("DriveList", "Drive"),
        QCoreApplication::translate("DriveList", "Manufacturer"),
        QCoreApplication::translate("DriveList", "Year")
    });
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->setAllColumnsShowFocus(true);
    list->setSortingEnabled(true);
    list->sortByColumn(0, Qt::AscendingOrder);
    list->header()->setStretchLastSection(false);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    root->addWidget(list, 1);

    auto *empty = new QLabel(QCoreApplication::translate("DriveList", "No matching drives."), &dialog);
    empty->setAlignment(Qt::AlignCenter);
    empty->hide();
    root->addWidget(empty);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto *addBtn  = buttons->button(QDialogButtonBox::Ok);
    addBtn->setText(QCoreApplication::translate("DriveList", "&Add"));
    root->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    struct Row {
        int      index;
        QVariant data;
        QString  label;
        QString  manufacturer;
        int      year;
    };
    QVector<Row> rows;
    int          preferredRow = 0;

    const int bridges = device == DEV_CDROM ? LptBridgesCdrom : device == DEV_RDISK ? LptBridgesHdd : LptBridgesNone;
    auto selectedRowIndex = [list]() -> int {
        auto *item = list->currentItem();
        return item ? item->data(0, Qt::UserRole).toInt() : -1;
    };
    auto validate = [&] {
        const int idx = selectedRowIndex();
        addBtn->setEnabled(channel->currentData().isValid() && idx >= 0 && idx < rows.size());
    };
    auto refreshChannels = [&] {
        const int idx = selectedRowIndex();
        if (!restrictChannels || bus->currentData().toInt() != HDD_BUS_LPT || idx < 0 || idx >= rows.size())
            return;
        const int port = channel->currentData().toInt();
        populateBusChannels(channel->model(), HDD_BUS_LPT, busTrackClass, bridges);
        const int previous = channel->findData(port);
        if (previous >= 0 && channel->model()->index(previous, 0).flags().testFlag(Qt::ItemIsEnabled))
            channel->setCurrentIndex(previous);
        else
            selectFreeChannel(channel, HDD_BUS_LPT);
        if (channel->currentIndex() >= 0)
            restrictChannels(channel, HDD_BUS_LPT, rows[idx].data.toInt());
    };
    auto refillList = [&] {
        const QSignalBlocker block(list);
        const int            prevChoice = selectedRowIndex();
        const int            wantRow    = (prevChoice >= 0 && prevChoice < rows.size()) ? prevChoice : preferredRow;
        list->clear();
        const QString     vendor = vendorFilter->currentData().toString();
        const QStringList tokens = search->text().trimmed().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        QTreeWidgetItem  *selected = nullptr;
        list->setSortingEnabled(false);
        for (const auto &r : rows) {
            if (!vendor.isEmpty() && r.manufacturer != vendor)
                continue;
            if (!tokens.isEmpty()) {
                const QString hay = r.label + QLatin1Char(' ') + r.manufacturer + QLatin1Char(' ') +
                                    (r.year ? QString::number(r.year) : QString());
                bool matched = true;
                for (const auto &tok : tokens) {
                    if (!hay.contains(tok, Qt::CaseInsensitive)) {
                        matched = false;
                        break;
                    }
                }
                if (!matched)
                    continue;
            }
            const QString yearText = r.year ? QString::number(r.year) : QStringLiteral("—");
            auto         *item     = new DriveCatalog::DriveRowItem(list, { r.label, r.manufacturer, yearText });
            item->setData(0, Qt::UserRole, r.index);
            item->setData(2, Qt::UserRole, static_cast<qulonglong>(r.year));
            item->setData(2, Qt::UserRole + 1, true);
            item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
            item->setSizeHint(0, QSize(0, dialog.fontMetrics().height() + 7));
            if (r.index == wantRow)
                selected = item;
        }
        list->setSortingEnabled(true);
        list->setCurrentItem(selected ? selected : list->topLevelItem(0));
        if (list->currentItem())
            list->scrollToItem(list->currentItem());
        empty->setVisible(list->topLevelItemCount() == 0);
        refreshChannels();
        validate();
    };
    auto update = [&] {
        const int  id     = bus->currentData().toInt();
        const bool single = singleDeviceBus(id);

        QComboBox scratch;
        types(scratch, id);
        preferredRow = qMax(0, scratch.currentIndex());
        rows.clear();
        rows.reserve(scratch.count());
        QSet<QString> vendors;
        bool          anyYear = false;
        for (int i = 0; i < scratch.count(); ++i) {
            const QString label = scratch.itemText(i);
            const auto    data  = scratch.itemData(i);
            const auto    meta  = DriveCatalog::lookupDrive(device, data.toInt(), label);
            if (!meta.manufacturer.isEmpty())
                vendors.insert(meta.manufacturer);
            if (meta.year > 0)
                anyYear = true;
            rows.append({ i, data, label, meta.manufacturer, meta.year });
        }

        {
            const QSignalBlocker blockVendor(vendorFilter);
            vendorFilter->clear();
            vendorFilter->addItem(QCoreApplication::translate("DriveList", "All manufacturers"), QString());
            QStringList sortedVendors(vendors.begin(), vendors.end());
            std::sort(sortedVendors.begin(), sortedVendors.end(), [](const QString &a, const QString &b) {
                return a.localeAwareCompare(b) < 0;
            });
            for (const auto &v : sortedVendors)
                vendorFilter->addItem(v, v);
            vendorFilter->setVisible(sortedVendors.size() > 1);
        }
        list->setColumnHidden(1, vendors.isEmpty());
        list->setColumnHidden(2, !anyYear);

        populateBusChannels(channel->model(), id, busTrackClass, bridges);
        /* On the floppy page the channel is the drive line, which is the slot. */
        if (!buses)
            channel->model()->removeRows(count, qMax(0, channel->count() - count));
        if (unit >= 0) {
            for (int i = channel->count() - 1; i >= 0; --i)
                if (channel->itemData(i).toInt() != unit)
                    channel->removeItem(i);
        }
        const bool available = selectFreeChannel(channel, id);
        if (single || !available) {
            channel->clear();
            const auto text = available ? QCoreApplication::translate("DriveList", "Default")
                                        : QCoreApplication::translate("DriveList", "No free channels");
            channel->addItem(text, available ? QVariant(0) : QVariant());
        }
        channel->setEnabled(available && !single && unit < 0);
        const bool pickable = available && rows.size() > 1;
        search->setEnabled(pickable);
        vendorFilter->setEnabled(pickable);
        sortMode->setEnabled(pickable);
        list->setEnabled(available && !rows.isEmpty());
        refillList();
    };

    connect(sortMode, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, [list](int idx) {
        static const struct { int col; Qt::SortOrder order; } modes[] = {
            { 0, Qt::AscendingOrder }, { 0, Qt::DescendingOrder },
            { 1, Qt::AscendingOrder }, { 2, Qt::AscendingOrder },
            { 2, Qt::DescendingOrder }
        };
        if (idx >= 0 && idx < 5)
            list->sortItems(modes[idx].col, modes[idx].order);
    });
    connect(list->header(), &QHeaderView::sortIndicatorChanged, &dialog, [sortMode](int col, Qt::SortOrder order) {
        const QSignalBlocker block(sortMode);
        int                  idx = 0;
        if (col == 0)
            idx = (order == Qt::DescendingOrder) ? 1 : 0;
        else if (col == 1)
            idx = 2;
        else if (col == 2)
            idx = (order == Qt::DescendingOrder) ? 4 : 3;
        sortMode->setCurrentIndex(idx);
    });
    connect(bus, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, update);
    connect(search, &QLineEdit::textChanged, &dialog, refillList);
    connect(vendorFilter, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refillList);
    connect(list, &QTreeWidget::currentItemChanged, &dialog, [&] {
        refreshChannels();
        validate();
    });
    connect(list, &QTreeWidget::itemActivated, &dialog, [&] {
        if (addBtn->isEnabled())
            dialog.accept();
    });
    connect(channel, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, validate);

    update();
    // Start with a usable bus even when the first controller is missing or full.
    for (int i = 1; i < bus->count() && !addBtn->isEnabled(); ++i)
        bus->setCurrentIndex(i);
    search->setFocus();
    if (dialog.exec() != QDialog::Accepted)
        return;

    const int match = selectedRowIndex();
    if (match < 0 || match >= rows.size() || !channel->currentData().isValid())
        return;
    const int slot = buses ? view->freeSlot(count) : channel->currentData().toInt();
    if ((slot < 0) || view->driveInSlot(slot).isValid())
        return;
    auto *item = view->driveModel()->itemFromIndex(view->addDrive(slot));
    apply(item->index(), bus->currentData().toInt(), channel->currentData().toInt(), rows[match].data.toInt());
    track(item->index(), true);
    view->regroup();
    view->setCurrentDrive(item->index());
    if (changed)
        changed();
    refresh();
    view->scrollTo(item->index());
    view->setFocus();
}
