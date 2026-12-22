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
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#ifndef QT_EXPANSION_TREE_HPP
#define QT_EXPANSION_TREE_HPP

#include "qt_expansion_controls.hpp"

#include <QIcon>
#include <QString>
#include <QVector>
#include <QWidget>

#include <functional>

class QHBoxLayout;
class QTreeWidget;
class QTreeWidgetItem;

namespace Expansion {

/* One node of the connection tree. The board and row name the same
   selection the board view uses: board 0 is the motherboard, higher numbers
   are the secondary boards in tab order. Row -1 selects the board itself;
   any other negative row is a heading that selects nothing. */
struct TreeEntry {
    int          board  = 0;
    int          row    = -1;
    int          parent = -1; // Index of the entry this one is connected to, or -1.
    QIcon        icon;
    QString      name;     // The connector or role, e.g. "Slot 3 · 32-bit PCI".
    QString      value;    // What is installed there, e.g. the card's name.
    QString      category; // Display label for custom device groups.
    QString      typeName; // Its name in the type view, if not the value.
    bool         empty      = false; // Holds nothing. With a category it is a device all the same, as a port is.
    bool         bus        = false; // Carries devices, but is on a card or bridge itself.
    TreeCategory categoryId = TreeCategory::Uncategorized;

    bool hasCategory() const { return categoryId != TreeCategory::Uncategorized || !category.isEmpty(); }
};

/* What the heading of a category says. */
QString categoryTitle(TreeCategory category);

/* The device tree: the same entries shown by connection or by category. */
class DeviceTree : public QWidget {
    Q_OBJECT

public:
    enum class View { Connection,
                      Type };

    explicit DeviceTree(QWidget *parent = nullptr);

    /* Rebuild the tree, keeping the selection and, for the same machine,
       what is open. Nodes with only empty places in them start closed. */
    void setEntries(const QVector<TreeEntry> &entries);
    /* Select the node for this board and row without calling navigate. */
    void select(int board, int row);
    /* The board and row of the selected node, if any. */
    bool current(int &board, int &row) const;
    /* The category of the selected heading in the category view. */
    QString      currentCategory() const;
    TreeCategory currentCategoryId() const;
    /* The row below the tree, for the receiver's buttons. */
    QHBoxLayout *footer() const { return footerRow; }

    /* A node was selected, or double-clicked: called for every node.
       activate returns whether it opens something for the node, and does
       that later, as it may rebuild the tree; otherwise the node opens or
       closes. The context menu is asked for every node. */
    std::function<void(int board, int row)>                          navigate;
    std::function<bool(int board, int row)>                          activate;
    std::function<void(int board, int row, const QPoint &globalPos)> contextMenu;
    /* The icon of a category's heading, and what to say beside its name. */
    std::function<QPair<QIcon, QString>(TreeCategory category)> heading;

private:
    void             rebuild(bool keepOpened = true);
    void             buildConnection();
    void             buildType();
    QTreeWidgetItem *addItem(QTreeWidgetItem *parent, const TreeEntry &entry, const QString &name,
                             const QString &value);
    QTreeWidgetItem *find(int board, int row) const;
    QString          location(const TreeEntry &entry) const;
    static QString   displayName(const TreeEntry &entry);
    static QString   key(const QTreeWidgetItem *item);

    QTreeWidget       *tree;
    QHBoxLayout       *footerRow;
    QVector<TreeEntry> entries;
    View               view        = View::Connection;
    bool               updating    = false;
    bool               hidingEmpty = false;
};

}

#endif
