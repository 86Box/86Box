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

#include "qt_drive_list.hpp"
#include "qt_iconindicators.hpp"

QIcon
Harddrives::controllerIcon(int bus, bool unowned)
{
    if (unowned)
        return QIcon(":/misc/qt/icons/warning.ico");
    switch (bus) {
        case HDD_BUS_SCSI:
            return QIcon(":/settings/qt/icons/scsi_controllers.ico");
        case TAPE_BUS_FDC:
            return QIcon(":/settings/qt/icons/floppy_tab.ico");
        case HDD_BUS_LPT:
            return QIcon(":/settings/qt/icons/parallel_ports.ico");
        default:
            return QIcon(":/settings/qt/icons/storage_controllers.ico");
    }
}

namespace {
using namespace Harddrives;

struct DriveGroup {
    enum Source { Controller, Floppy, Parallel, Optical };
    Source source;
    int id;
    int order;
    QString title;
    QIcon icon;
    QList<QModelIndex> rows;
};

/** @brief Use the hard disk controller plan, plus removable-only interfaces. */
class DriveGroups {
public:
    void add(const QModelIndex &index, int device)
    {
        const int bus = device == DEV_FDD ? TAPE_BUS_FDC : index.data(Qt::UserRole).toInt();
        const int channel = device == DEV_FDD ? index.row() : index.data(Qt::UserRole + 1).toInt();
        if (channel == CHANNEL_NONE) {
            missing.rows.append(index);
            return;
        }

        if (bus == TAPE_BUS_FDC) {
            auto *settings = Settings::settings;
            auto *box = settings->findChild<QComboBox *>("comboBoxFD");
            const int card = IS_ARCH(settings->currentMachine(), MACHINE_PC98) ? FDC_INTERNAL
                             : (box && box->currentIndex() >= 0 ? box->currentData().toInt() : fdc_current[0]);
            if (card == FDC_NONE) {
                missing.rows.append(index);
                return;
            }
            const auto *dev = card > FDC_INTERNAL ? fdc_card_getdevice(card) : nullptr;
            const auto name = dev ? QString::fromUtf8(dev->short_name ? dev->short_name : dev->name)
                                  : QCoreApplication::translate("DriveList", "Floppy disk controller");
            const int unit = channel >> 2;
            append(index, DriveGroup::Floppy, unit, unit, QString("%1 (FDC %2)").arg(name).arg(unit), controllerIcon(bus, false));
        } else if (bus == HDD_BUS_LPT && device == DEV_TAPE) {
            if (lptPortEnabled(channel))
                append(index, DriveGroup::Parallel, channel, channel,
                       QCoreApplication::translate("DriveList", "Parallel port %1").arg(channel + 1), controllerIcon(bus, false));
            else
                missing.rows.append(index);
        } else if (bus == HDD_BUS_IDE || bus == HDD_BUS_ATAPI || bus == HDD_BUS_SCSI || bus == HDD_BUS_LPT) {
            const int group = controllers.groupOf(bus, channel);
            if (controllers.unowned(group))
                missing.rows.append(index);
            else
                append(index, DriveGroup::Controller, group, controllers.order(group), controllers.title(group), controllerIcon(bus, false));
        } else {
            // Proprietary CD interfaces do not belong to an IDE or SCSI controller.
            append(index, DriveGroup::Optical, bus, bus, channelName(bus, CHANNEL_NONE), QIcon(":/settings/qt/icons/cdrom.ico"));
        }
    }

    bool grouped() const { return !groups.isEmpty() || !missing.rows.isEmpty(); }
    QList<DriveGroup> groups;
    DriveGroup missing { DriveGroup::Controller, 0, 0, QCoreApplication::translate("DriveList", "No controller"), controllerIcon(0, true), {} };

private:
    ControllerGroups controllers;

    void append(const QModelIndex &index, DriveGroup::Source source, int id, int order, const QString &title, const QIcon &icon)
    {
        for (auto &group : groups) {
            if (group.source == source && group.id == id) {
                group.rows.append(index);
                return;
            }
        }
        groups.append(DriveGroup { source, id, order, title, icon, { index } });
    }
};

// The settings pages, channel tracker and manager links use flat drive IDs.
// Create the tree for any nonempty list. Persistent indexes keep the same drive
// selected across controller changes without reordering the emulator arrays.
class ControllerView final : public QObject {
public:
    ControllerView(QTreeView *source, QPushButton *properties, int device)
        : QObject(source), source(source), properties(properties), device(device)
    {
        refresh.setSingleShot(true);
        connect(&refresh, &QTimer::timeout, this, &ControllerView::rebuild);
        auto schedule = [this] { refresh.start(0); };
        auto *model = source->model();
        connect(model, &QAbstractItemModel::dataChanged, this, schedule);
        connect(model, &QAbstractItemModel::rowsInserted, this, schedule);
        connect(model, &QAbstractItemModel::rowsRemoved, this, schedule);
        connect(model, &QAbstractItemModel::modelReset, this, schedule);
        connect(source->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this] {
            if (tree && !tree->isHidden())
                selectCurrent();
        });
        source->parentWidget()->installEventFilter(this);
        schedule();
    }

private:
    QTreeView *source;
    QPushButton *properties;
    int device;
    QTimer refresh;
    QTreeView *tree = nullptr;
    QStandardItemModel *items = nullptr;

    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::Show)
            refresh.start(0);
        return false;
    }

    void selectCurrent()
    {
        const QSignalBlocker blocker(tree->selectionModel());
        const auto index = source->currentIndex().siblingAtColumn(0);
        const auto matches = items->match(items->index(0, 0), Qt::UserRole,
                                          QVariant::fromValue(QPersistentModelIndex(index)), 1,
                                          Qt::MatchExactly | Qt::MatchRecursive);
        tree->setCurrentIndex(matches.value(0));
    }

    void createTree()
    {
        tree = new QTreeView(source->parentWidget());
        items = new QStandardItemModel(tree);
        tree->setModel(items);
        tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
        tree->setObjectName(source->objectName() + "ByController");
        tree->hide();
        tree->setRootIsDecorated(false);
        tree->setItemsExpandable(false);
        tree->setExpandsOnDoubleClick(false);
        tree->setUniformRowHeights(true);
        tree->setIndentation(source->fontMetrics().height());
        tree->setTextElideMode(Qt::ElideMiddle);
        tree->header()->setStretchLastSection(source->header()->stretchLastSection());
        tree->setAlternatingRowColors(true);
        tree->setSelectionBehavior(QAbstractItemView::SelectRows);
        tree->setIconSize(QSize(16, 16));
        QStringList labels;
        for (int i = 0; i < source->model()->columnCount(); ++i)
            labels.append(source->model()->headerData(source->header()->logicalIndex(i), Qt::Horizontal).toString());
        items->setHorizontalHeaderLabels(labels);
        connect(tree->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this](const QModelIndex &item) {
            const auto idx = item.siblingAtColumn(0).data(Qt::UserRole).value<QPersistentModelIndex>();
            if (idx.isValid() && idx.row() != source->currentIndex().row())
                source->setCurrentIndex(idx);
        });
        connect(tree, &QTreeView::doubleClicked, this, [this](const QModelIndex &index) {
            if (index.parent().isValid())
                properties->click();
        });
    }

    void addGroup(const DriveGroup &group)
    {
        if (group.rows.isEmpty())
            return;
        auto *heading = new QStandardItem(group.title);
        items->appendRow(heading);
        tree->setFirstColumnSpanned(heading->row(), {}, true);
        heading->setFlags(Qt::NoItemFlags);
        auto font = tree->font();
        font.setBold(true);
        heading->setFont(font);
        heading->setForeground(tree->palette().text());
        QIcon icon(group.icon);
        icon.addPixmap(icon.pixmap(16), QIcon::Disabled);
        heading->setIcon(icon);

        for (const auto &index : group.rows) {
            const int bus = index.data(Qt::UserRole).toInt();
            const int channel = index.data(Qt::UserRole + 1).toInt();
            QList<QStandardItem *> row;
            for (int i = 0; i < items->columnCount(); ++i) {
                const int column = source->header()->logicalIndex(i);
                const auto cell = index.siblingAtColumn(column);
                auto *item = new QStandardItem(column == 0 && device != DEV_FDD ? channelName(bus, channel) : cell.data().toString());
                item->setData(cell.data(Qt::TextAlignmentRole), Qt::TextAlignmentRole);
                const auto tip = cell.data(Qt::ToolTipRole).toString();
                item->setToolTip(tip.isEmpty() ? cell.data().toString() : tip);
                row.append(item);
            }
            row.first()->setData(QVariant::fromValue(QPersistentModelIndex(index)), Qt::UserRole);
            row.first()->setIcon(index.data(Qt::DecorationRole).value<QIcon>());
            heading->appendRow(row);
        }
        tree->expand(heading->index());
    }

    void rebuild()
    {
        auto *page = source->parentWidget();
        if (!page->isVisible())
            return;
        DriveGroups plan;
        auto *model = source->model();
        for (int row = 0; row < model->rowCount(); ++row) {
            const auto idx = model->index(row, 0);
            if (!source->isRowHidden(row, {}) && idx.data(Qt::UserRole).toInt())
                plan.add(idx, device);
        }

        if (plan.grouped() && !tree)
            createTree();
        if (!tree)
            return;
        if (plan.grouped() == tree->isHidden()) {
            QWidget *from = plan.grouped() ? source : tree;
            QWidget *to = plan.grouped() ? tree : source;
            const bool focus = from->hasFocus();
            delete page->layout()->replaceWidget(from, to);
            from->hide();
            source->setFocusProxy(plan.grouped() ? tree : nullptr);
            to->show();
            if (focus)
                to->setFocus();
        }
        const QSignalBlocker selectionBlocker(tree->selectionModel());
        items->removeRows(0, items->rowCount());
        if (!plan.grouped())
            return;
        std::stable_sort(plan.groups.begin(), plan.groups.end(), [](const DriveGroup &a, const DriveGroup &b) {
            return a.source == b.source ? a.order < b.order : a.source < b.source;
        });
        for (auto &group : plan.groups) {
            if (device != DEV_FDD) {
                auto order = [](const QModelIndex &i) {
                    return ControllerGroups::channelOrder(i.data(Qt::UserRole).toInt(), i.data(Qt::UserRole + 1).toInt());
                };
                std::stable_sort(group.rows.begin(), group.rows.end(), [order](const QModelIndex &a, const QModelIndex &b) {
                    return order(a) < order(b);
                });
            }
            addGroup(group);
        }
        addGroup(plan.missing);
        for (int i = 0; i < items->columnCount(); ++i) {
            const int column = source->header()->logicalIndex(i);
            if (source->header()->sectionResizeMode(column) == QHeaderView::Stretch) {
                tree->header()->setSectionResizeMode(i, QHeaderView::Stretch);
            } else if (i + 1 < items->columnCount() || !tree->header()->stretchLastSection()) {
                tree->resizeColumnToContents(i);
                tree->setColumnWidth(i, tree->columnWidth(i) + tree->fontMetrics().horizontalAdvance("M"));
            }
        }
        selectCurrent();
    }
};
} // namespace

static QIcon
driveIcon(int device)
{
    switch (device) {
        case DEV_HDD:   return QIcon(":/settings/qt/icons/hard_disk.ico");
        case DEV_FDD:   return QIcon(":/settings/qt/icons/floppy_35.ico");
        case DEV_CDROM: return QIcon(":/settings/qt/icons/cdrom.ico");
        case DEV_RDISK: return QIcon(":/settings/qt/icons/rdisk.ico");
        case DEV_TAPE:  return QIcon(":/settings/qt/icons/tape.ico");
        case DEV_MD:
        case DEV_MO:    return QIcon(":/settings/qt/icons/mo.ico");
        default:        return {};
    }
}

QLabel *
Harddrives::setupDriveView(QTreeView *view, QWidget *controls, QHBoxLayout *actions, QPushButton *remove,
                            Snapshot snapshot, int device, QPushButton *create, QPushButton *existing)
{
    view->setAlternatingRowColors(true);
    view->setUniformRowHeights(true);
    view->setTextElideMode(Qt::ElideMiddle);
    auto *empty = new QLabel(QCoreApplication::translate("DriveList", "No drives"), view->viewport());
    empty->setAlignment(Qt::AlignCenter);
    empty->setEnabled(false);
    empty->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *layout = new QVBoxLayout(view->viewport());
    layout->addWidget(empty);
    auto *page = view->parentWidget();
    auto *properties = new QPushButton(QCoreApplication::translate("DriveList", "&Properties…"), page);
    properties->setObjectName("driveProperties");
    properties->setIcon(QIcon(":/settings/qt/icons/settings.ico"));
    const auto icon = driveIcon(device);
    create->setIcon(getIconWithIndicator(icon, create->iconSize(), QIcon::Normal, New));
    if (existing)
        existing->setIcon(getIconWithIndicator(icon, existing->iconSize(), QIcon::Normal, Browse));
    actions->insertWidget(actions->indexOf(remove), properties);
    controls->hide();
    auto activeDrive = [view, device] {
        const auto idx = view->currentIndex();
        if (!idx.isValid() || view->isRowHidden(idx.row(), idx.parent()))
            return false;
        // A hard disk is always a child. Its top-level rows are controller headings.
        return device != DEV_HDD || idx.parent().isValid();
    };
    auto edit = [view, page, controls, snapshot, activeDrive, device] {
        const auto idx = view->currentIndex();
        if (!activeDrive())
            return;

        // Editors normally update the pending configuration as each field changes.
        // Keep a transaction for Cancel, including channel reservations and audio.
        auto *model = view->model();
        // Regrouping can invalidate an index but keeps the same standard items.
        auto *anchor = static_cast<QStandardItemModel *>(model)->itemFromIndex(idx.siblingAtColumn(0));
        const auto tracking = *busTrackClass;
        const auto restore = snapshot(idx.row());
        QVector<QMap<int, QVariant>> values;
        for (int i = 0; i < model->columnCount(); ++i)
            values.append(model->itemData(idx.siblingAtColumn(i)));

        QDialog dialog(page);
        dialog.setWindowTitle(device == DEV_HDD ? QCoreApplication::translate("DriveList", "Hard disk properties")
                                               : QCoreApplication::translate("DriveList", "Drive %1 properties").arg(idx.row() + 1));
        dialog.setWindowIcon(idx.siblingAtColumn(0).data(Qt::DecorationRole).value<QIcon>());
        auto *form = new QVBoxLayout(&dialog);
        form->addWidget(controls);
        controls->show();
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form->addWidget(buttons);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        dialog.resize(qMax(dialog.sizeHint().width(), view->fontMetrics().horizontalAdvance(QLatin1Char('M')) * 38),
                      dialog.sizeHint().height());
        const int result = dialog.exec();
        controls->hide();
        controls->setParent(page);
        if (result != QDialog::Accepted) {
            for (int i = 0; i < values.size(); ++i) {
                const auto cell = anchor->index().siblingAtColumn(i);
                const auto now = model->itemData(cell);
                for (auto it = now.cbegin(); it != now.cend(); ++it)
                    if (!values[i].contains(it.key()))
                        model->setData(cell, QVariant(), it.key());
                model->setItemData(cell, values[i]);
            }
            *busTrackClass = tracking;
            if (restore)
                restore();
        }
        view->setFocus();
    };
    QObject::connect(properties, &QPushButton::clicked, view, edit);
    QObject::connect(view, &QTreeView::doubleClicked, view, edit);
    auto update = [view, remove, properties, icon, activeDrive] {
        const auto idx = view->currentIndex();
        remove->setEnabled(activeDrive());
        properties->setEnabled(remove->isEnabled());
        const auto drive = idx.siblingAtColumn(0).data(Qt::DecorationRole).value<QIcon>();
        remove->setIcon(getIconWithIndicator(drive.isNull() ? icon : drive, remove->iconSize(), QIcon::Normal, Eject));
    };
    QObject::connect(view->selectionModel(), &QItemSelectionModel::currentRowChanged, remove, update);
    QObject::connect(view->model(), &QAbstractItemModel::rowsRemoved, remove, update);
    auto updateEmpty = [view, empty] { empty->setVisible(!view->model()->rowCount()); };
    QObject::connect(view->model(), &QAbstractItemModel::rowsInserted, empty, updateEmpty);
    QObject::connect(view->model(), &QAbstractItemModel::rowsRemoved, empty, updateEmpty);
    if (device != DEV_HDD)
        new ControllerView(view, properties, device);
    updateEmpty();
    update();
    return empty;
}

Harddrives::DriveList::DriveList(QTreeView *view, QWidget *controls, const QString &title, int device,
                                QComboBox *buses, Types types, Apply apply)
    : QObject(view)
    , view(view)
    , title(title)
    , device(device)
    , buses(buses)
    , types(types)
    , apply(apply)
{
    auto *page = view->parentWidget();
    auto *actions = new QHBoxLayout;
    create = new QPushButton(QCoreApplication::translate("SettingsHarddisks", "&New…"), page);
    erase = new QPushButton(QCoreApplication::translate("SettingsHarddisks", "&Remove"), page);
    create->setObjectName("new" + view->objectName().mid(8));
    erase->setObjectName("remove" + view->objectName().mid(8));
    actions->addWidget(create);
    actions->addStretch();
    actions->addWidget(erase);
    static_cast<QVBoxLayout *>(page->layout())->addLayout(actions);
    connect(create, &QPushButton::clicked, this, &DriveList::add);
    connect(erase, &QPushButton::clicked, this, &DriveList::remove);
    empty = setupDriveView(view, controls, actions, erase, [this](int row) -> Rollback {
        const auto undo = snapshot ? snapshot(row) : Rollback();
        return [this, undo] {
            if (undo)
                undo();
            const auto idx = this->view->currentIndex();
            this->view->setCurrentIndex({});
            this->view->setCurrentIndex(idx);
            if (changed)
                changed();
        };
    }, device, create);

    auto *model = view->model();
    const int column = model->columnCount();
    model->insertColumn(column);
    model->setHeaderData(column, Qt::Horizontal, QCoreApplication::translate("DriveList", "Drive"));
    for (int i = 0; i < model->rowCount(); ++i)
        model->setData(model->index(i, column), i + 1);
    view->header()->moveSection(column, 0);
    view->header()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    if (buses)
        buses->removeItem(buses->findData(0));
    refresh();
}

void
Harddrives::DriveList::refresh(bool editable)
{
    auto *model = view->model();
    int count = 0;
    QModelIndex first;
    for (int i = 0; i < model->rowCount(); ++i) {
        const auto idx = model->index(i, 0);
        const bool active = idx.data(Qt::UserRole).toInt() != 0;
        view->setRowHidden(i, {}, !active);
        if (active) {
            if (!first.isValid())
                first = idx;
            ++count;
        }
    }
    const auto current = view->currentIndex();
    if (!current.isValid() || view->isRowHidden(current.row(), {}))
        view->setCurrentIndex(first);
    empty->setVisible(!count);
    create->setVisible(editable);
    erase->setVisible(editable);
    create->setEnabled(count < model->rowCount());
    erase->setEnabled(count > 0);
    for (int i = 0; i < model->columnCount() - 2; ++i) {
        view->resizeColumnToContents(i);
        view->setColumnWidth(i, view->columnWidth(i) + view->fontMetrics().horizontalAdvance("MM"));
    }
}

void
Harddrives::DriveList::track(const QModelIndex &idx, bool active)
{
    const int bus = buses ? idx.data(Qt::UserRole).toInt() : TAPE_BUS_FDC;
    int channel = buses ? idx.data(Qt::UserRole + 1).toInt() : idx.row();
    if (bus == HDD_BUS_LPT && channel != CHANNEL_NONE)
        channel &= 3;
    if (channel != CHANNEL_NONE)
        busTrackClass->device_track(active, device, bus, channel);
}

void
Harddrives::DriveList::remove()
{
    auto idx = view->currentIndex().siblingAtColumn(0);
    if (!idx.isValid() || !idx.data(Qt::UserRole).toInt())
        return;
    track(idx, false);
    apply(idx, 0, 0, 0);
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
    auto *model = view->model();
    int row = 0;
    while (row < model->rowCount() && model->index(row, 0).data(Qt::UserRole).toInt())
        ++row;
    if (row == model->rowCount())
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
        form->addRow(QCoreApplication::translate("DriveList", "&Bus:"), bus);
    } else {
        bus->hide();
        bus->addItem("FDC", TAPE_BUS_FDC);
    }
    form->addRow(buses ? QCoreApplication::translate("DriveList", "&Channel:")
                       : QCoreApplication::translate("DriveList", "&Drive:"), channel);
    form->addRow(QCoreApplication::translate("DriveList", "&Type:"), type);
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
        if (!buses)
            for (int i = 0; i < channel->count(); ++i)
                channel->setItemText(i, QString::number(i + 1));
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

    if (!buses)
        row = channel->currentData().toInt();
    const auto idx = model->index(row, 0);
    if (!idx.isValid() || idx.data(Qt::UserRole).toInt())
        return;
    const int match = selectedType();
    if (match < 0 || !channel->currentData().isValid())
        return;
    apply(idx, bus->currentData().toInt(), channel->currentData().toInt(), type->itemData(match).toInt());
    track(idx, true);
    if (changed)
        changed();
    refresh();
    view->setCurrentIndex(idx);
    view->scrollTo(idx);
    view->setFocus();
}
