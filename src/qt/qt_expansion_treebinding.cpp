/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Binds the device tree to the Expansion settings page.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#include "qt_expansion_treecommon.hpp"
#include "qt_expansion_controls.hpp"

#include <QGroupBox>
#include <QPushButton>
#include <QScrollArea>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "qt_settings.hpp"
#include "qt_settingsexpansion.hpp"

using Expansion::TreeCategory;
using namespace Expansion::Tree;

ExpansionTreeBinding::ExpansionTreeBinding(SettingsExpansion *page)
    : QObject(page)
    , page(page)
{
    /* The board view keeps working hidden: it still computes the details
       shown beside the tree. The tree takes the place of its canvas, and
       the board tabs become tree nodes. */
    auto *canvas = page->findChild<QScrollArea *>("expansionCanvas");
    tabs         = page->tabs;
    group        = page->boardGroup;
    tree         = new Expansion::DeviceTree(group);
    if (group) {
        if (auto *layout = qobject_cast<QVBoxLayout *>(group->layout())) {
            layout->addWidget(tree, 1);
            add = new QPushButton(tr("&Add…"), group);
            add->setObjectName("expansionTreeAdd");
            tree->footer()->insertWidget(0, add);
            connect(add, &QPushButton::clicked, this, &ExpansionTreeBinding::addDevice);
        }
    }
    if (canvas)
        canvas->hide();

    tree->navigate = [this](int board, int row) {
        show(board, row);
    };
    tree->activate = [this](int board, int row) {
        const bool machine = board == 0 && row == -1;
        const auto other   = row <= OtherRow ? others.value(OtherRow - row) : Other {};
        if (row < 0 && !machine && !other.target)
            return false; // A bus or a heading.
        QTimer::singleShot(0, this, [this, board, row, machine, other] {
            /* Not if another node was selected since. */
            int nowBoard = -1, nowRow = -1;
            if (!tree->current(nowBoard, nowRow) || nowBoard != board || nowRow != row)
                return;
            show(board, row);
            if (row >= 0)
                this->page->editRow(row);
            else if (machine) {
                if (auto *button = this->page->findChild<QPushButton *>("expansionMachine"))
                    button->click();
            } else
                open(other);
        });
        return true;
    };
    tree->contextMenu = [this](int board, int row, const QPoint &pos) {
        show(board, row);
        this->page->showSlotContextMenu(row, pos);
    };
}

/* Opens the page of an entry that another page edits. */
void
ExpansionTreeBinding::open(Other other)
{
    if (!other.target || !Settings::settings)
        return;
    Settings::settings->showManagerProperty(other.target, other.index);
    /* A page with tabs opens on the one asked for. */
    if (other.tab) {
        if (auto *tab = page->window()->findChild<QWidget *>(other.tab)) {
            for (auto *up = tab->parentWidget(); up; up = up->parentWidget()) {
                if (auto *tabs = qobject_cast<QTabWidget *>(up)) {
                    tabs->setCurrentWidget(tab);
                    break;
                }
            }
        }
    }
}

/* Only offer Add for actions that can open an editor. */
void
ExpansionTreeBinding::updateAdd()
{
    if (!add)
        return;
    int        board = 0, row = -1;
    const bool any    = tree->current(board, row);
    const auto node   = qMakePair(board, row);
    const bool memory = memoryRows.contains(node) || tree->currentCategoryId() == TreeCategory::Memory;
    add->setEnabled(any && (memory || addOpens.contains(node) || categoryPage().target || availableSlot(node).second >= FirstSlot));
}

/* The page that adds to the selected category heading, if it has one. */
ExpansionTreeBinding::Other
ExpansionTreeBinding::categoryPage() const
{
    const auto category = tree->currentCategoryId();
    for (const auto &drive : drivePages)
        if (category == drive.category)
            return { drive.target, 0 };
    switch (category) {
        case TreeCategory::Input:
            return { "Keyboard", 0 };
        case TreeCategory::Usb:
            return { "Serial", 0, "tabUsb" };
        case TreeCategory::Ports:
            return { "Serial", 0 };
        default:
            return {};
    }
}

QPair<int, int>
ExpansionTreeBinding::availableSlot(const QPair<int, int> &node) const
{
    const auto category = tree->currentCategoryId();
    if (!page->layoutError.isEmpty() || emptySlots.isEmpty() || (category == TreeCategory::Uncategorized && !freeSlots.contains(node)))
        return { -1, -1 };
    page->ensureCardPages();
    if (category == TreeCategory::Uncategorized) {
        const auto free = freeSlots.value(node);
        for (int row : free)
            if (page->cardChoices(node.first, row - FirstSlot, category))
                return { node.first, row };
    } else {
        // Prefer a motherboard slot over a slot behind a bridge.
        for (const bool host : { true, false })
            for (const auto &slot : emptySlots)
                if ((slot.first == hostBoard()) == host && page->cardChoices(slot.first, slot.second - FirstSlot, category))
                    return slot;
    }
    return { -1, -1 };
}

void
ExpansionTreeBinding::addDevice()
{
    int board = 0, row = -1;
    if (!tree->current(board, row))
        return;
    const auto node = qMakePair(board, row);
    if (memoryRows.contains(node) || tree->currentCategoryId() == TreeCategory::Memory) {
        show(0, MemoryRow);
        page->editSystem(true);
        return;
    }
    if (const auto target = categoryPage(); target.target) {
        open(target);
        return;
    }
    if (const auto opens = addOpens.constFind(node); opens != addOpens.cend()) {
        open(*opens);
        return;
    }
    const auto category = tree->currentCategoryId();
    const auto slot     = availableSlot(node);
    if (slot.second >= FirstSlot) {
        show(slot.first, slot.second);
        page->chooseCard(slot.second - FirstSlot, category);
    }
}

/* The board whose slots take the cards: the motherboard, or the riser that
   the machine comes with. */
int
ExpansionTreeBinding::hostBoard() const
{
    return page->layout.riser ? 1 : 0;
}

void
ExpansionTreeBinding::show(int board, int row)
{
    if (board < 0 || board >= tabs->count())
        return;
    /* Showing another board rebuilds the page and the tree, and a row the
       page has none for shows the board: keep the row asked for selected. */
    echo = false;
    if (board != page->active)
        tabs->setCurrentIndex(board);
    page->selectRow(row < 0 ? -1 : row);
    echo = true;
    tree->select(board, row);
    updateAdd();
}

void
ExpansionTreeBinding::selected(int row)
{
    if (!echo)
        return;
    /* A secondary board in a slot is shown as that slot's card. */
    if (row < 0 && page->active > 0) {
        const auto &host       = page->hosts.value(page->active - 1);
        const int   parent     = hostBoard();
        const auto &connectors = parent ? page->children.first().connectors : page->layout.connectors;
        for (int i = 0; !host.isEmpty() && i < connectors.size(); i++) {
            if (connectors[i].id == host) {
                tree->select(parent, FirstSlot + i);
                updateAdd();
                return;
            }
        }
    }
    tree->select(page->active, row);
    updateAdd();
}
