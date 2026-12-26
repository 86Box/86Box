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

#include <QCheckBox>
#include <QGroupBox>
#include <QMenu>
#include <QPushButton>
#include <QTimer>
#include <QScrollArea>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <iterator>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
}

#include "qt_settings.hpp"
#include "qt_settings_completer.hpp"
#include "qt_settingsexpansion.hpp"
#include "qt_settingspcmcia.hpp"
#include "qt_settingsports.hpp"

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
            connect(add, &QPushButton::clicked, this, [this] {
                if (!add->menu()) // Else Qt opens that.
                    addDevice();
            });
            /* As wide with the arrow of a menu as without. */
            QMenu none;
            add->setMenu(&none);
            add->setMinimumWidth(add->sizeHint().width());
            add->setMenu(nullptr);
            remove = new QPushButton(tr("&Remove"), group);
            remove->setObjectName("expansionTreeRemove");
            tree->footer()->insertWidget(1, remove);
            connect(remove, &QPushButton::clicked, this, &ExpansionTreeBinding::removeDevice);
            /* As they are on the screen: before the filter. */
            if (auto *filter = tree->findChild<QCheckBox *>("expansionTreeHideEmpty")) {
                QWidget::setTabOrder(add, remove);
                QWidget::setTabOrder(remove, filter);
            }
        }
    }
    if (canvas)
        canvas->hide();

    tree->navigate = [this](int board, int row) {
        show(board, row);
        updateButtons();
    };
    tree->activate = [this](int board, int row) {
        /* A category heading and a bus add to it, as the button does. */
        const bool category = tree->currentCategoryId() != TreeCategory::Uncategorized;
        if ((category || busRows.contains({ board, row })) && add && add->isEnabled()) {
            QTimer::singleShot(0, this, [this] { addDevice(); });
            return true;
        }
        if (category)
            return openCategory();
        const bool machine = board == 0 && row == -1;
        const auto other   = row <= OtherRow ? others.value(OtherRow - row) : Other { };
        if (row < 0 && !machine && !other.target && other.bus < 0)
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
    tree->heading = [this](TreeCategory category) {
        const auto *found = categoryOf(category);
        return qMakePair(found ? icon(found->icon) : QIcon(),
                         found && found->plug == PlugMemory ? memoryTotal : QString());
    };
    tree->contextMenu = [this](int board, int row, const QPoint &pos) {
        show(board, row);
        showMenu(board, row, pos);
    };
}

/* Edits an entry that another page holds: with a choice of the tree's own
   for a free place or port, else on that page. */
void
ExpansionTreeBinding::open(const Other &other)
{
    if (other.plug == PlugProcessor)
        page->editRow(CpuRow);
    else if (other.plug || (!other.target && other.bus >= 0))
        offer(other);
    else
        openPage(other);
}

void
ExpansionTreeBinding::openPage(const Other &other)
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

/* Add works on a bus or category with a free slot that takes a card, that
   slot, the memory, a storage controller with a free place and that place;
   else it is greyed out. */
void
ExpansionTreeBinding::updateButtons()
{
    if (!add || !remove)
        return;
    int        board = 0, row = -1;
    const bool any  = tree->current(board, row);
    const auto node = qMakePair(board, row);
    remove->setEnabled(any && canRemove(board, row));
    const auto other = addTarget();
    add->setEnabled(any && (onMemory() || other.target || other.plug || other.bus >= 0 || availableSlot(node).second >= FirstSlot));
    /* The menu drops down from the button, with an arrow to tell. */
    if (auto *old = add->menu()) {
        add->setMenu(nullptr);
        old->deleteLater();
    }
    if (add->isEnabled())
        add->setMenu(choiceMenu(other));
    add->setToolTip(busRows.contains(node) && !freeSlots.contains(node) ? tr("No free slot on this bus") : QString());
}

/* What a category heading opens when there is no slot to add a card to. */
bool
ExpansionTreeBinding::openCategory()
{
    const auto *found = categoryOf(tree->currentCategoryId());
    if (!found || found->page < 0)
        return false;
    QTimer::singleShot(0, this, [this, found] {
        Settings::settings->openPageDialog(found->page, QString::fromLatin1(found->tab));
        page->refresh();
    });
    return true;
}

bool
ExpansionTreeBinding::onMemory() const
{
    int board = 0, row = -1;
    if (!tree->current(board, row))
        return false;
    return memoryRows.contains({ board, row }) || tree->currentCategoryId() == TreeCategory::Memory;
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

ExpansionTreeBinding::Other
ExpansionTreeBinding::addTarget() const
{
    int board = 0, row = -1;
    if (!tree->current(board, row) || onMemory() || freeSlots.contains({ board, row }))
        return { };
    if (const auto *found = categoryOf(tree->currentCategoryId()); found && found->target)
        return { found->target, 0, found->tab, nullptr, -1, -1, -1, found->plug };
    return addOpens.value({ board, row });
}

void
ExpansionTreeBinding::addDevice()
{
    int board = 0, row = -1;
    if (!tree->current(board, row))
        return;
    const auto node = qMakePair(board, row);
    if (onMemory()) {
        show(0, MemoryRow);
        page->editSystem(true);
        return;
    }
    if (const auto other = addTarget(); other.target || other.plug || other.bus >= 0) {
        open(other);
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
    updateButtons();
}

/* The page has no row for a bus, a port or a drive: when it has none
   selected, one of those stays selected in the tree, rather than the board
   the page falls back to. */
bool
ExpansionTreeBinding::keepsSelection(int row) const
{
    int treeBoard = 0, treeRow = 0;
    return row < 0 && tree->current(treeBoard, treeRow) && treeRow < 0;
}

void
ExpansionTreeBinding::selected(int row)
{
    if (!echo || keepsSelection(row))
        return;
    /* A secondary board in a slot is shown as that slot's card. */
    if (row < 0 && page->active > 0) {
        const auto &host       = page->hosts.value(page->active - 1);
        const int   parent     = hostBoard();
        const auto &connectors = parent ? page->children.first().connectors : page->layout.connectors;
        for (int i = 0; !host.isEmpty() && i < connectors.size(); i++) {
            if (connectors[i].id == host) {
                tree->select(parent, FirstSlot + i);
                updateButtons();
                return;
            }
        }
    }
    tree->select(page->active, row);
    updateButtons();
}

/* A network card that is not in a slot of a board, or a modem: Routing > Network has it.
   The port that it is on does not count. */
bool
ExpansionTreeBinding::onNetwork(const Other &other) const
{
    if (!qstrcmp(other.target, "NIC"))
        return true;
    if (!qstrcmp(other.target, "Pcmcia")) {
        const auto *pcmcia = page->window()->findChild<SettingsPcmcia *>();
        return pcmcia && other.index > 0 && !pcmcia->netCardName(other.index - 1).isEmpty(); // 0 is the controller.
    }
    const auto *ports = page->window()->findChild<SettingsPorts *>();
    return other.onPort && other.plug == PlugCom && ports && ports->modemPorts().contains(other.port);
}

/* What can be done with a node. The menu of a slot is the board view's. */
void
ExpansionTreeBinding::showMenu(int board, int row, const QPoint &pos)
{
    const auto node    = qMakePair(board, row);
    const auto other   = row <= OtherRow ? others.value(OtherRow - row) : Other { };
    const bool heading = tree->currentCategoryId() != TreeCategory::Uncategorized;
    const bool drives  = addOpens.contains(node);
    QMenu      menu;
    QAction   *adds = nullptr, *changes = nullptr, *edits = nullptr, *removes = nullptr, *pages = nullptr, *routes = nullptr;
    /* The menu of the Add button is here too, where it has one. */
    const auto addMenu = [&](const QString &name) {
        if (auto *offered = add ? add->menu() : nullptr) {
            offered->setTitle(name);
            return menu.addMenu(offered);
        }
        return menu.addAction(name);
    };

    if (row >= FirstSlot && !memoryRows.contains(node)) {
        if (drives) {
            adds = addMenu(tr("Add drive…"));
            if (!adds->menu())
                connect(adds, &QAction::triggered, this, [this] { addDevice(); }, Qt::QueuedConnection);
        }
        page->showSlotContextMenu(row, pos, menu.actions());
        return;
    }
    if (other.view) {
        edits   = menu.addAction(tr("Properties…"));
        removes = menu.addAction(tr("&Remove"));
        removes->setEnabled(canRemove(board, row));
    } else if (memoryRows.contains(node))
        changes = menu.addAction(tr("Change memory…"));
    else if (row == CpuRow)
        changes = menu.addAction(tr("Change processor…"));
    else if (heading) {
        adds = addMenu(tr("&Add…"));
        adds->setEnabled(add->isEnabled());
    } else if (busRows.contains(node)) {
        adds = menu.addAction(freeSlots.contains(node) ? tr("Add card…") : tr("No free slot on this bus"));
        adds->setEnabled(add->isEnabled());
    } else if (board == 0 && row == -1)
        changes = menu.addAction(tr("Change machine…"));
    else {
        if (drives)
            adds = addMenu(addOpens.value(node).bus >= 0 ? tr("Add drive…") : tr("&Add…"));
        if (other.target && !(drives && other.plug)) // Nothing to change on a free port.
            changes = menu.addAction(tr("Change…"));
        /* Change on a port in use opens the page already. */
        if (other.plug == PlugKeyboard || (drives && other.plug))
            pages = menu.addAction(tr("Settings page…"));
        if (onNetwork(other))
            routes = menu.addAction(icon("routing"), SettingsExpansion::tr("Routing…"));
        if (canRemove(board, row))
            removes = menu.addAction(tr("&Remove"));
    }
    if (menu.isEmpty())
        return;
    const auto *chosen = menu.exec(pos);
    if (!chosen)
        return;
    if (chosen == adds)
        addDevice();
    else if (chosen == changes)
        tree->activate(board, row);
    else if (chosen == pages)
        openPage(other);
    else if (chosen == routes)
        Settings::settings->openRouting(Expansion::cardStyle(Expansion::CardKind::Network).routingTab);
    else if (chosen == edits)
        editDrive(other);
    else if (chosen == removes)
        removeDevice();
}
