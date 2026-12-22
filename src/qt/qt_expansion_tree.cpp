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
 *          Inspired by the Device Manager of Windows: the same devices
 *          can be shown by connection (what is plugged into what) or by
 *          category.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#include "qt_expansion_tree.hpp"

#include <QCheckBox>
#include <QCoreApplication>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMap>
#include <QPersistentModelIndex>
#include <QSet>
#include <QStyle>
#include <QTreeWidget>
#include <QTimer>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

namespace Expansion {

namespace {
    constexpr int BoardRole    = Qt::UserRole;
    constexpr int RowRole      = Qt::UserRole + 1;
    constexpr int CategoryRole = Qt::UserRole + 2; // On the category headings.

    QString categoryTitle(TreeCategory category)
    {
        switch (category) {
            case TreeCategory::Uncategorized:
                return {};
            case TreeCategory::Motherboard:
                return QCoreApplication::translate("ExpansionTreeBinding", "Motherboard");
            case TreeCategory::Bridges:
                return QCoreApplication::translate("ExpansionTreeBinding", "Buses and bridges");
            case TreeCategory::Processor:
                return QCoreApplication::translate("ExpansionTreeBinding", "Processor");
            case TreeCategory::Memory:
                return QCoreApplication::translate("ExpansionTreeBinding", "Memory");
            case TreeCategory::Display:
                return QCoreApplication::translate("ExpansionTreeBinding", "Display");
            case TreeCategory::Capture:
                return QCoreApplication::translate("ExpansionTreeBinding", "Video capture");
            case TreeCategory::Sound:
                return QCoreApplication::translate("ExpansionTreeBinding", "Sound");
            case TreeCategory::Network:
                return QCoreApplication::translate("ExpansionTreeBinding", "Network");
            case TreeCategory::Storage:
                return QCoreApplication::translate("ExpansionTreeBinding", "Storage controllers");
            case TreeCategory::Disks:
                return QCoreApplication::translate("ExpansionTreeBinding", "Hard disks");
            case TreeCategory::Floppy:
                return QCoreApplication::translate("ExpansionTreeBinding", "Floppy drives");
            case TreeCategory::Cdrom:
                return QCoreApplication::translate("ExpansionTreeBinding", "CD-ROM drives");
            case TreeCategory::Removable:
                return QCoreApplication::translate("ExpansionTreeBinding", "Removable disks");
            case TreeCategory::Mo:
                return QCoreApplication::translate("ExpansionTreeBinding", "MO drives");
            case TreeCategory::Md:
                return QCoreApplication::translate("ExpansionTreeBinding", "MD DATA drives");
            case TreeCategory::Tape:
                return QCoreApplication::translate("ExpansionTreeBinding", "Tape drives");
            case TreeCategory::Input:
                return QCoreApplication::translate("ExpansionTreeBinding", "Input devices");
            case TreeCategory::Ports:
                return QCoreApplication::translate("ExpansionTreeBinding", "Ports (COM & LPT)");
            case TreeCategory::Printers:
                return QCoreApplication::translate("ExpansionTreeBinding", "Printers");
            case TreeCategory::Usb:
                return QCoreApplication::translate("ExpansionTreeBinding", "USB");
            case TreeCategory::Pcmcia:
                return QCoreApplication::translate("ExpansionTreeBinding", "PCMCIA");
            case TreeCategory::Other:
                return QCoreApplication::translate("ExpansionTreeBinding", "Other peripherals");
        }
        Q_UNREACHABLE();
    }
}

DeviceTree::DeviceTree(QWidget *parent)
    : QWidget(parent)
{
    setObjectName("expansionDeviceTree");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    auto *bar   = new QHBoxLayout;
    auto *label = new QLabel(tr("&View:"));
    auto *views = new QComboBox;
    views->setObjectName("expansionTreeView");
    views->addItem(tr("Connections"), int(View::Connection));
    views->addItem(tr("Categories"), int(View::Type));
    label->setBuddy(views);
    bar->addWidget(label);
    bar->addWidget(views);
    bar->addStretch();
    layout->addLayout(bar);

    tree = new QTreeWidget;
    tree->setObjectName("expansionTree");
    tree->setColumnCount(2);
    tree->header()->setStretchLastSection(true);
    tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    tree->setUniformRowHeights(true);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    tree->setExpandsOnDoubleClick(false); // See activate.
    layout->addWidget(tree, 1);

    /* Below the tree: the receiver's buttons on the left, the filter on
       the right. */
    footerRow       = new QHBoxLayout;
    auto *hideEmpty = new QCheckBox(tr("&Hide empty slots"));
    hideEmpty->setObjectName("expansionTreeHideEmpty");
    footerRow->addStretch();
    footerRow->addWidget(hideEmpty);
    layout->addLayout(footerRow);

    connect(views, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, views](int index) {
        view = View(views->itemData(index).toInt());
        rebuild();
    });
    connect(hideEmpty, &QCheckBox::toggled, this, [this](bool checked) {
        hidingEmpty = checked;
        rebuild();
    });
    connect(tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (updating || !item || !navigate)
            return;
        /* A board switch rebuilds the tree. Drop stale requests after a
           refresh or rapid keyboard navigation. */
        const QPersistentModelIndex index(tree->indexFromItem(item));
        QTimer::singleShot(0, this, [this, index] {
            if (index.isValid() && index == tree->currentIndex().siblingAtColumn(0))
                navigate(index.data(BoardRole).toInt(), index.data(RowRole).toInt());
        });
    });
    connect(tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item) {
        if (!item)
            return;
        const int board = item->data(0, BoardRole).toInt(), row = item->data(0, RowRole).toInt();
        /* A node that opens nothing opens or closes instead. */
        if (!activate || !activate(board, row))
            item->setExpanded(!item->isExpanded());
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
DeviceTree::addItem(QTreeWidgetItem *parent, const TreeEntry &entry, const QString &name, const QString &value)
{
    auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
    item->setIcon(0, entry.icon);
    item->setText(0, name);
    item->setText(1, value);
    item->setData(0, BoardRole, entry.board);
    item->setData(0, RowRole, entry.row);
    /* An empty slot or socket is greyed, so what the machine holds stands out. */
    if (entry.empty) {
        const int size = style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, tree);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        item->setIcon(0, QIcon(entry.icon.pixmap(QSize(size, size), devicePixelRatioF(), QIcon::Disabled)));
#else
        item->setIcon(0, QIcon(entry.icon.pixmap(QSize(size, size), QIcon::Disabled)));
#endif
        item->setForeground(1, palette().brush(QPalette::Disabled, QPalette::Text));
    }
    return item;
}

void
DeviceTree::setEntries(const QVector<TreeEntry> &list)
{
    entries = list;
    rebuild();
}

void
DeviceTree::rebuild()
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
    if (view == View::Type)
        buildType();
    else
        buildConnection();

    for (QTreeWidgetItemIterator it(tree); *it; ++it)
        (*it)->setExpanded(!collapsed.contains(key(*it)));
    if (auto *item = find(board, row))
        tree->setCurrentItem(item);
    updating = false;
}

void
DeviceTree::buildConnection()
{
    tree->setHeaderLabels({ tr("Connector"), tr("Device") });
    QVector<QTreeWidgetItem *> items;
    items.reserve(entries.size());
    for (const auto &entry : entries) {
        /* An empty slot holds nothing, so hiding it hides no other node. */
        if (hidingEmpty && entry.empty) {
            items.append(nullptr);
            continue;
        }
        auto *parent = entry.parent >= 0 && entry.parent < items.size() ? items[entry.parent] : nullptr;
        items.append(addItem(parent, entry, entry.name, entry.value));
    }
}

void
DeviceTree::buildType()
{
    tree->setHeaderLabels({ tr("Device"), tr("Location") });
    /* Categories and the devices in them, sorted by name. */
    QMap<QPair<TreeCategory, QString>, QTreeWidgetItem *> categories;
    for (const auto &entry : entries) {
        if (!entry.hasCategory() || entry.empty)
            continue;
        auto *&heading = categories[qMakePair(entry.categoryId, entry.category)];
        if (!heading) {
            TreeEntry group;
            group.row  = entry.categoryId == TreeCategory::Uncategorized ? -2 - int(TreeCategory::Other) - categories.size()
                                                                         : -2 - int(entry.categoryId);
            group.icon = entry.categoryIcon.isNull() ? entry.icon : entry.categoryIcon;
            heading    = addItem(nullptr, group, entry.category.isEmpty() ? categoryTitle(entry.categoryId) : entry.category, {});
            heading->setData(0, CategoryRole, int(entry.categoryId));
        }
        addItem(heading, entry, displayName(entry), location(entry));
    }
    tree->sortItems(0, Qt::AscendingOrder);
    for (auto *heading : categories)
        heading->sortChildren(0, Qt::AscendingOrder);
}

/* Where a device is plugged in: its connector, the bus that is on, and
   the card that carries it, if any, e.g. "Slot 2 · PCI bus on DEC 21150". */
QString
DeviceTree::location(const TreeEntry &entry) const
{
    QString where = entry.name;
    int     up    = entry.parent;
    /* A device known by its role alone is placed by its bus. */
    if (displayName(entry) == entry.name && up >= 0 && up < entries.size() && entries[up].parent >= 0) {
        where = entries[up].name;
        up    = entries[up].parent;
    } else if (up >= 0 && up < entries.size() && !entries[up].hasCategory() && entries[up].parent >= 0) {
        where = tr("%1 · %2").arg(where, entries[up].name);
        up    = entries[up].parent;
    }
    for (; up >= 0 && up < entries.size(); up = entries[up].parent) {
        if (entries[up].hasCategory() && !entries[up].empty)
            return tr("%1 on %2").arg(where, displayName(entries[up]));
    }
    return where;
}

bool
DeviceTree::current(int &board, int &row) const
{
    const auto *item = tree->currentItem();
    if (!item)
        return false;
    board = item->data(0, BoardRole).toInt();
    row   = item->data(0, RowRole).toInt();
    return true;
}

QString
DeviceTree::currentCategory() const
{
    const auto *item = tree->currentItem();
    return item && item->data(0, CategoryRole).isValid() ? item->text(0) : QString();
}

TreeCategory
DeviceTree::currentCategoryId() const
{
    const auto *item = tree->currentItem();
    return item ? TreeCategory(item->data(0, CategoryRole).toInt()) : TreeCategory::Uncategorized;
}

/* A device by its name, or by its role if it has none, e.g. a bridge. */
QString
DeviceTree::displayName(const TreeEntry &entry)
{
    if (!entry.typeName.isEmpty())
        return entry.typeName;
    return entry.value.isEmpty() ? entry.name : entry.value;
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
