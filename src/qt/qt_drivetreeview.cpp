/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          List of drives grouped by the controller that owns them.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include "qt_drivetreeview.hpp"

#include <algorithm>

#include <QFont>
#include <QHash>
#include <QHeaderView>
#include <QHelpEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QStandardItemModel>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QToolTip>
#include <QVBoxLayout>

#include "qt_harddrive_common.hpp"

namespace {
/**
 * @brief Keeps the cells that reach the right edge of the list off it.
 *
 * Their text and highlight end the list's right margin short of the edge,
 * so the text elides there rather than being cut off.
 */
class DriveItemDelegate : public QStyledItemDelegate {
public:
    explicit DriveItemDelegate(DriveTreeView *view)
        : QStyledItemDelegate(view)
        , view(view)
    {
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem opt = option;

        if (opt.rect.right() >= view->viewport()->rect().right())
            opt.rect.setRight(view->viewport()->rect().right() - view->rightMargin());
        QStyledItemDelegate::paint(painter, opt, index);
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize size = QStyledItemDelegate::sizeHint(option, index);

        /* The last column needs the margin besides its contents. */
        const auto *header = view->header();
        for (int visual = header->count() - 1; visual >= 0; visual--) {
            const int logical = header->logicalIndex(visual);

            if (header->isSectionHidden(logical))
                continue;
            if (logical == index.column())
                size.rwidth() += view->rightMargin();
            break;
        }

        return size;
    }

private:
    DriveTreeView *view;
};
}

DriveTreeView::DriveTreeView(QWidget *parent)
    : QTreeView(parent)
{
    setItemDelegate(new DriveItemDelegate(this));
    setAlternatingRowColors(true);
    setUniformRowHeights(true);
    setTextElideMode(Qt::ElideMiddle);
    setRootIsDecorated(false);
    setItemsExpandable(false);
    setExpandsOnDoubleClick(false);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setEditTriggers(QAbstractItemView::NoEditTriggers);

    placeholder = new QLabel(tr("No drives"), viewport());
    placeholder->setAlignment(Qt::AlignCenter);
    placeholder->setEnabled(false);
    placeholder->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *layout = new QVBoxLayout(viewport());
    layout->addWidget(placeholder);

    connect(this, &QTreeView::doubleClicked, this, [this](const QModelIndex &index) {
        const auto drive = index.siblingAtColumn(0);
        if (drive.isValid() && !drive.data(DataGroup).toBool())
            emit propertiesRequested(this);
    });
}

void
DriveTreeView::setModel(QAbstractItemModel *model)
{
    QTreeView::setModel(model);

    if (model != nullptr) {
        connect(model, &QAbstractItemModel::rowsInserted, this, &DriveTreeView::updatePlaceholder);
        connect(model, &QAbstractItemModel::rowsRemoved, this, &DriveTreeView::updatePlaceholder);
        connect(model, &QAbstractItemModel::modelReset, this, &DriveTreeView::updatePlaceholder);
    }
    if (selectionModel() != nullptr)
        connect(selectionModel(), &QItemSelectionModel::currentRowChanged, this, &DriveTreeView::onCurrentRowChanged);
    updatePlaceholder();
}

QStandardItemModel *
DriveTreeView::driveModel() const
{
    return qobject_cast<QStandardItemModel *>(model());
}

int
DriveTreeView::rightMargin() const
{
    return style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, this) + 1;
}

void
DriveTreeView::drawRow(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    /* The row's background and highlight end where its cells do. */
    painter->save();
    painter->setClipRect(viewport()->rect().adjusted(0, 0, -rightMargin(), 0), Qt::IntersectClip);
    QTreeView::drawRow(painter, option, index);
    painter->restore();
}

void
DriveTreeView::updatePlaceholder()
{
    placeholder->setVisible((model() == nullptr) || (model()->rowCount() == 0));
}

void
DriveTreeView::onCurrentRowChanged(const QModelIndex &current)
{
    /* Moving the rows about in regroup() changes nothing. */
    if (regrouping)
        return;

    const auto drive = current.siblingAtColumn(0);

    emit currentDriveChanged((drive.isValid() && !drive.data(DataGroup).toBool()) ? drive : QModelIndex());
}

QModelIndex
DriveTreeView::currentDrive() const
{
    const auto cur = (selectionModel() != nullptr) ? selectionModel()->currentIndex().siblingAtColumn(0) : QModelIndex();

    if (!cur.isValid() || cur.data(DataGroup).toBool())
        return QModelIndex();

    return cur;
}

void
DriveTreeView::setCurrentDrive(const QModelIndex &drive)
{
    if (drive.isValid())
        selectionModel()->setCurrentIndex(drive.siblingAtColumn(0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    else
        selectionModel()->clearCurrentIndex();
}

QList<QModelIndex>
DriveTreeView::drives() const
{
    QList<QModelIndex> list;
    QList<QModelIndex> ungrouped;
    const auto        *items = model();

    if (items == nullptr)
        return list;

    for (int top = 0; top < items->rowCount(); top++) {
        const auto idx = items->index(top, 0);

        if (idx.data(DataGroup).toBool()) {
            for (int row = 0; row < items->rowCount(idx); row++)
                list.append(items->index(row, 0, idx));
        } else
            ungrouped.append(idx);
    }

    return list + ungrouped;
}

QModelIndex
DriveTreeView::driveInSlot(int slot) const
{
    for (const auto &drive : drives()) {
        if (drive.data(DataSlot).toInt() == slot)
            return drive;
    }

    return QModelIndex();
}

int
DriveTreeView::freeSlot(int count) const
{
    QList<int> used;

    for (const auto &drive : drives())
        used.append(drive.data(DataSlot).toInt());
    for (int slot = 0; slot < count; slot++) {
        if (!used.contains(slot))
            return slot;
    }

    return -1;
}

QModelIndex
DriveTreeView::addDrive(int slot)
{
    auto                  *items = driveModel();
    QList<QStandardItem *> row;

    for (int column = 0; column < items->columnCount(); column++)
        row.append(new QStandardItem());
    row.first()->setData(slot, DataSlot);
    items->appendRow(row);

    return row.first()->index();
}

void
DriveTreeView::removeDrive(const QModelIndex &drive)
{
    const auto col = drive.siblingAtColumn(0);
    if (!col.isValid())
        return;

    auto          *items = driveModel();
    const auto     list  = drives();
    const int      pos   = list.indexOf(col);
    QStandardItem *next  = nullptr;
    if ((pos + 1) < list.size())
        next = items->itemFromIndex(list[pos + 1]);
    else if (pos > 0)
        next = items->itemFromIndex(list[pos - 1]);

    regrouping = true;
    items->removeRow(col.row(), col.parent());
    setCurrentDrive(next ? next->index() : QModelIndex());
    regrouping = false;

    /* Its group goes if it was the last drive in it. */
    regroup();
    emit currentDriveChanged(next ? next->index() : QModelIndex());
}

void
DriveTreeView::regroup()
{
    auto *items = driveModel();
    if (regrouping || (items == nullptr))
        return;

    Harddrives::ControllerGroups groups;
    const auto     curIdx  = currentDrive();
    QStandardItem *current = curIdx.isValid() ? items->itemFromIndex(curIdx) : nullptr;

    struct Drive {
        QStandardItem *item;
        int            group;
        int            order;
        int            slot;
    };
    QList<Drive> list;
    for (const auto &idx : drives()) {
        const int bus     = idx.data(DataBus).toInt();
        const int channel = idx.data(DataChannel).toInt();

        list.append({ items->itemFromIndex(idx), groups.groupOf(bus, channel, deviceType, idx.data(DataSlot).toInt()),
                      Harddrives::ControllerGroups::channelOrder(bus, channel), idx.data(DataSlot).toInt() });
    }
    std::stable_sort(list.begin(), list.end(), [&groups](const Drive &a, const Drive &b) {
        const int orderA = groups.order(a.group);
        const int orderB = groups.order(b.group);

        if (orderA != orderB)
            return orderA < orderB;
        if (a.group != b.group)
            return a.group < b.group;
        if (a.order != b.order)
            return a.order < b.order;
        return a.slot < b.slot;
    });

    bool same = true;
    int  top  = 0;
    for (int i = 0; same && (i < list.size()); top++) {
        const int      group  = list[i].group;
        QStandardItem *header = items->item(top);
        int            row    = 0;

        if ((header == nullptr) || !header->data(DataGroup).toBool() || (header->text() != groups.title(group))) {
            same = false;
            break;
        }
        for (; same && (i < list.size()) && (list[i].group == group); i++, row++)
            same = (header->child(row) == list[i].item);
        same = same && (header->rowCount() == row);
    }
    if (same && (items->rowCount() == top))
        return;

    regrouping = true;

    QHash<QStandardItem *, QList<QStandardItem *>> rows;
    for (int row = items->rowCount() - 1; row >= 0; row--) {
        QStandardItem *item = items->item(row);

        if (item->data(DataGroup).toBool()) {
            while (item->rowCount() > 0) {
                const auto taken = item->takeRow(0);
                rows.insert(taken.first(), taken);
            }
        } else {
            const auto taken = items->takeRow(row);
            rows.insert(taken.first(), taken);
        }
    }
    items->removeRows(0, items->rowCount());

    int            lastGroup = -1;
    QStandardItem *header    = nullptr;
    for (const auto &drive : list) {
        if (drive.group != lastGroup) {
            QList<QStandardItem *> headerRow;
            for (int column = 0; column < items->columnCount(); column++) {
                auto *item = new QStandardItem();
                item->setFlags(Qt::ItemIsEnabled);
                item->setData(true, DataGroup);
                headerRow.append(item);
            }
            header = headerRow.first();
            header->setText(groups.title(drive.group));
            header->setIcon(Harddrives::controllerIcon(drive.item->data(DataBus).toInt(), groups.unowned(drive.group)));
            QFont font = header->font();
            font.setBold(true);
            header->setFont(font);
            items->appendRow(headerRow);
            setFirstColumnSpanned(items->rowCount() - 1, QModelIndex(), true);
            lastGroup = drive.group;
        }
        header->appendRow(rows.value(drive.item));
    }
    expandAll();

    if (current != nullptr)
        setCurrentDrive(current->index());

    regrouping = false;
}

QModelIndex
DriveTreeView::moveCursor(CursorAction cursorAction, Qt::KeyboardModifiers modifiers)
{
    const QModelIndex moved = QTreeView::moveCursor(cursorAction, modifiers);

    if (!moved.isValid() || (moved.flags() & Qt::ItemIsSelectable))
        return moved;

    bool down;
    switch (cursorAction) {
        case MoveDown:
        case MovePageDown:
        case MoveEnd:
        case MoveNext:
            down = true;
            break;
        case MoveUp:
        case MovePageUp:
        case MoveHome:
        case MovePrevious:
            down = false;
            break;
        default:
            /* Any other move onto such a row: stay. */
            return currentIndex();
    }

    /* Skip such rows the way the cursor went, or else back the other way
       (Home may land on a row that cannot be selected). */
    for (int pass = 0; pass < 2; pass++) {
        QModelIndex index = moved;
        while (index.isValid() && !(index.flags() & Qt::ItemIsSelectable))
            index = (down != (pass == 1)) ? indexBelow(index) : indexAbove(index);
        if (index.isValid())
            return index;
    }

    return currentIndex();
}

void
DriveTreeView::mousePressEvent(QMouseEvent *event)
{
    const QModelIndex index = indexAt(event->pos());

    if (index.isValid() && !(index.flags() & Qt::ItemIsSelectable)) {
        setFocus(Qt::MouseFocusReason);
        event->accept();
        return;
    }

    QTreeView::mousePressEvent(event);
}

void
DriveTreeView::mouseDoubleClickEvent(QMouseEvent *event)
{
    const QModelIndex index = indexAt(event->pos());

    if (index.isValid() && !(index.flags() & Qt::ItemIsSelectable)) {
        event->accept();
        return;
    }

    QTreeView::mouseDoubleClickEvent(event);
}

bool
DriveTreeView::viewportEvent(QEvent *event)
{
    if ((event->type() != QEvent::ToolTip) || !rowToolTip)
        return QTreeView::viewportEvent(event);

    const auto *help = static_cast<QHelpEvent *>(event);
    const auto  idx  = indexAt(help->pos());
    QString     text;
    if (idx.isValid() && !idx.siblingAtColumn(0).data(DataGroup).toBool())
        text = rowToolTip(idx.siblingAtColumn(0));
    if (text.isEmpty()) {
        QToolTip::hideText();
        event->ignore();
    } else {
        /* The tooltip stays while the pointer is on the same row. */
        QRect row = visualRect(idx);
        row.setLeft(0);
        row.setRight(viewport()->width());
        QToolTip::showText(help->globalPos(), text, viewport(), row);
    }
    return true;
}
