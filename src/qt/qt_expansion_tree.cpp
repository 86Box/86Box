/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Device tree view of the Expansion settings.
 *
 *          Like the Device Manager of Windows, it shows the devices by
 *          connection: what is plugged into what.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#include "qt_expansion_tree.hpp"

#include <QHeaderView>
#include <QSet>
#include <QTreeWidget>
#include <QTimer>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

namespace Expansion {

namespace {
    constexpr int BoardRole = Qt::UserRole;
    constexpr int RowRole   = Qt::UserRole + 1;
}

DeviceTree::DeviceTree(QWidget *parent)
    : QWidget(parent)
{
    setObjectName("expansionDeviceTree");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    tree = new QTreeWidget;
    tree->setObjectName("expansionTree");
    tree->setColumnCount(2);
    tree->setHeaderLabels({ tr("Connector"), tr("Device") });
    tree->header()->setStretchLastSection(true);
    tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    tree->setUniformRowHeights(true);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(tree, 1);

    connect(tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (updating || !item || !navigate)
            return;
        /* Queued: the receiver may rebuild the tree, deleting this item. */
        const int board = item->data(0, BoardRole).toInt(), row = item->data(0, RowRole).toInt();
        QTimer::singleShot(0, this, [this, board, row] { navigate(board, row); });
    });
    connect(tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item) {
        const int row = item ? item->data(0, RowRole).toInt() : -1;
        if (row < 0 || !activate)
            return;
        const int board = item->data(0, BoardRole).toInt();
        QTimer::singleShot(0, this, [this, board, row] { activate(board, row); });
    });
    connect(tree, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        auto *item = tree->itemAt(pos);
        if (!item || item->data(0, RowRole).toInt() < 0 || !contextMenu)
            return;
        tree->setCurrentItem(item);
        contextMenu(item->data(0, BoardRole).toInt(), item->data(0, RowRole).toInt(),
                    tree->viewport()->mapToGlobal(pos));
    });
}

QString
DeviceTree::key(const QTreeWidgetItem *item)
{
    return QStringLiteral("%1:%2:%3")
        .arg(item->data(0, BoardRole).toInt())
        .arg(item->data(0, RowRole).toInt())
        .arg(item->text(0));
}

QTreeWidgetItem *
DeviceTree::find(int board, int row) const
{
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        if ((*it)->data(0, BoardRole).toInt() == board && (*it)->data(0, RowRole).toInt() == row)
            return *it;
    }
    return nullptr;
}

QTreeWidgetItem *
DeviceTree::addItem(QTreeWidgetItem *parent, const TreeEntry &entry)
{
    auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
    item->setIcon(0, entry.icon);
    item->setText(0, entry.name);
    item->setText(1, entry.value);
    item->setData(0, BoardRole, entry.board);
    item->setData(0, RowRole, entry.row);
    if (entry.empty)
        item->setForeground(1, palette().brush(QPalette::Disabled, QPalette::Text));
    return item;
}

void
DeviceTree::setEntries(const QVector<TreeEntry> &entries)
{
    updating = true;
    QSet<QString> collapsed;
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        if ((*it)->childCount() && !(*it)->isExpanded())
            collapsed.insert(key(*it));
    }
    const auto *current = tree->currentItem();
    const int   board   = current ? current->data(0, BoardRole).toInt() : 0;
    const int   row     = current ? current->data(0, RowRole).toInt() : -1;

    tree->clear();
    QVector<QTreeWidgetItem *> items;
    items.reserve(entries.size());
    for (const auto &entry : entries) {
        auto *parent = entry.parent >= 0 && entry.parent < items.size() ? items[entry.parent] : nullptr;
        items.append(addItem(parent, entry));
    }

    for (auto *item : items)
        item->setExpanded(!collapsed.contains(key(item)));
    if (auto *item = find(board, row))
        tree->setCurrentItem(item);
    updating = false;
}

void
DeviceTree::select(int board, int row)
{
    auto *item = find(board, row);
    if (!item || item == tree->currentItem())
        return;
    updating = true;
    tree->setCurrentItem(item);
    tree->scrollToItem(item);
    updating = false;
}

}
