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
#include <QHash>
#include <QStyle>
#include <QScrollBar>
#include <QTreeWidget>
#include <QTimer>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

namespace Expansion {

namespace {
    constexpr int BoardRole    = Qt::UserRole;
    constexpr int RowRole      = Qt::UserRole + 1;
    constexpr int CategoryRole = Qt::UserRole + 2; // On the category headings.
    constexpr int EmptyRole    = Qt::UserRole + 3;

    /* Whether a node has nothing but empty places in it. */
    bool
    holdsNothing(const QTreeWidgetItem *item)
    {
        for (int i = 0; i < item->childCount(); i++) {
            if (!item->child(i)->data(0, EmptyRole).toBool())
                return false;
        }
        return item->childCount() > 0;
    }
}

QString
categoryTitle(TreeCategory category)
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
    auto *title = new QLabel(tr("&Device tree:"));
    title->setBuddy(tree);
    layout->addWidget(title);
    layout->addWidget(tree, 1);

    /* Below the tree: the receiver's buttons on the left, the filter on
       the right. */
    footerRow       = new QHBoxLayout;
    auto *hideEmpty = new QCheckBox(tr("&Hide empty slots"));
    hideEmpty->setObjectName("expansionTreeHideEmpty");
    footerRow->addStretch();
    footerRow->addWidget(hideEmpty);
    layout->addLayout(footerRow);

    /* What was selected may not be shown any more: then the machine is, and
       the receiver is told. */
    const auto refill = [this] {
        int        board = 0, row = -1, newBoard = 0, newRow = -1;
        const bool had = current(board, row);
        rebuild();
        if (current(newBoard, newRow) ? !had || (newBoard == board && newRow == row) : !had)
            return;
        select(0, -1);
        if (navigate)
            navigate(0, -1);
    };
    connect(views, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, views, refill](int index) {
        view = View(views->itemData(index).toInt());
        refill();
    });
    connect(hideEmpty, &QCheckBox::toggled, this, [this, refill](bool checked) {
        hidingEmpty = checked;
        refill();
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
        if (!item || !contextMenu)
            return;
        tree->setCurrentItem(item);
        /* After navigate for the selection above, which may rebuild the tree. */
        const int board = item->data(0, BoardRole).toInt(), row = item->data(0, RowRole).toInt();
        QTimer::singleShot(0, this, [this, board, row, at = tree->viewport()->mapToGlobal(pos)] {
            contextMenu(board, row, at);
        });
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
    item->setData(0, EmptyRole, entry.empty);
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
    const bool sameMachine = !entries.isEmpty() && !list.isEmpty() && entries.first().name == list.first().name;
    entries                = list;
    rebuild(sameMachine);
}

void
DeviceTree::rebuild(bool keepOpened)
{
    updating = true;
    /* What the user opened or closed stays so. A closed node that held
       nothing is not noted, so it opens once something is in it. */
    QHash<QString, bool> opened;
    for (QTreeWidgetItemIterator it(tree); keepOpened && *it; ++it) {
        if ((*it)->childCount() && ((*it)->isExpanded() || !holdsNothing(*it)))
            opened.insert(key(*it), (*it)->isExpanded());
    }
    const auto *current = tree->currentItem();
    const int   board   = current ? current->data(0, BoardRole).toInt() : 0;
    const int   row     = current ? current->data(0, RowRole).toInt() : -1;
    const int   scroll  = tree->verticalScrollBar()->value();
    const auto  name    = current ? current->text(0) : QString();

    tree->clear();
    if (view == View::Type)
        buildType();
    else
        buildConnection();

    for (QTreeWidgetItemIterator it(tree); *it; ++it)
        (*it)->setExpanded(opened.value(key(*it), !holdsNothing(*it)));
    auto *item = find(board, row);
    if (item && row < -1 && item->text(0) != name)
        item = nullptr; // Another machine's port or drive has the number now.
    if (item)
        tree->setCurrentItem(item);
    /* Stay where the user was; the range is only known once laid out. */
    tree->doItemsLayout();
    tree->verticalScrollBar()->setValue(scroll);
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
    for (auto entry : entries) {
        if (!entry.hasCategory())
            continue;
        auto *&under = categories[qMakePair(entry.categoryId, entry.category)];
        if (!under) {
            const bool custom = entry.categoryId == TreeCategory::Uncategorized;
            const auto look   = heading && !custom ? heading(entry.categoryId) : QPair<QIcon, QString>(entry.icon, {});
            TreeEntry  group;
            group.row  = custom ? -2 - int(TreeCategory::Other) - int(categories.size()) : -2 - int(entry.categoryId);
            group.icon = look.first;
            under      = addItem(nullptr, group, custom ? entry.category : categoryTitle(entry.categoryId), look.second);
            under->setData(0, CategoryRole, int(entry.categoryId));
        }
        entry.empty = false; // A port with nothing in it is still there.
        addItem(under, entry, displayName(entry), location(entry));
    }
    tree->sortItems(0, Qt::AscendingOrder);
    for (auto *item : categories)
        item->sortChildren(0, Qt::AscendingOrder);
}

/* Where a device is plugged in: its connector, the bus that is on, and
   the card that carries it, if any, e.g. "Slot 2 · PCI bus on DEC 21150".
   A bus has its slot type for a connector, and what it is part of. */
QString
DeviceTree::location(const TreeEntry &entry) const
{
    int up = entry.parent;
    if (up < 0 || up >= entries.size())
        return { };
    if (entry.bus) {
        if (entries[up].parent < 0)
            return entry.value.isEmpty() ? tr("Onboard") : tr("%1 · %2").arg(entry.value, tr("Onboard"));
        const auto carrier = displayName(entries[up]);
        return entry.value.isEmpty() ? carrier : tr("%1 on %2").arg(entry.value, carrier);
    }
    QString where = entry.name;
    /* A device whose name tells its connector is placed by what that is on. */
    if (displayName(entry).contains(entry.name) && entries[up].parent >= 0) {
        where = entries[up].name;
        up    = entries[up].parent;
    }
    if ((entries[up].bus || !entries[up].hasCategory()) && entries[up].parent >= 0) {
        where = tr("%1 · %2").arg(where, entries[up].name);
        up    = entries[up].parent;
    }
    /* Everything is on the machine in the end, which goes without saying. */
    for (; entries[up].parent >= 0; up = entries[up].parent) {
        if (entries[up].hasCategory() && !entries[up].bus && !entries[up].empty)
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
    return entry.bus || entry.value.isEmpty() ? entry.name : entry.value;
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
