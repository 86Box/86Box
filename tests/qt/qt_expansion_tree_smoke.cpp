/*
 * 86Box    Device tree smoke test, run inside the real Settings dialog.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Linux LD_PRELOAD helper: see qt_expansion_tree_smoke.py, which starts
 * 86Box with --settings and this in it. It walks the tree as a user would,
 * by the widgets' object names, and exits with 0 if all went well.
 */
#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>

#include <cstdio>
#include <cstdlib>

namespace {

using Node = QPair<int, int>; // Board and row.

[[noreturn]] void
finish(int code)
{
    fflush(nullptr);
    _Exit(code);
}

[[noreturn]] void
fail(const QString &what)
{
    fprintf(stderr, "smoke: FAIL: %s\n", qPrintable(what));
    finish(1);
}

Node
nodeOf(const QTreeWidgetItem *item)
{
    return { item->data(0, Qt::UserRole).toInt(), item->data(0, Qt::UserRole + 1).toInt() };
}

void
settle()
{
    for (int i = 0; i < 4; i++)
        QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

struct Smoke {
    QPointer<QDialog>     dialog;
    QPointer<QTreeWidget> tree;
    QPointer<QComboBox>   views;
    QPointer<QCheckBox>   hideEmpty;
    int                   opened = 0; // Dialogs closed again.
    QString               adding;     // The kind of drive to add, not close.
    bool                  inContext = false; // Adding from the context menu.
    bool                  refusing = false; // It must not be offered.
    QImage                offered;    // The icon of what was picked.
    QStringList           choices;    // What the last menu or dialog offered.
    int                   menus      = 0; // Context menus closed again.
    bool                  removing   = false; // Take Remove from the next one.
    bool                  cancelling = false; // Take the first entry of the menu, and cancel its dialog.

    QList<Node> nodes() const
    {
        QList<Node> list;
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            list.append(nodeOf(*it));
        return list;
    }
    QTreeWidgetItem *find(const Node &node) const
    {
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            if (nodeOf(*it) == node)
                return *it;
        }
        return nullptr;
    }

    void dump() const
    {
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            int depth = 0;
            for (auto *up = (*it)->parent(); up; up = up->parent())
                depth++;
            fprintf(stderr, "smoke: %*s%s | %s\n", depth * 2, "", qPrintable((*it)->text(0)), qPrintable((*it)->text(1)));
        }
    }

    /* The page's own notes beside the tree, such as cards without a slot. */
    void notes() const
    {
        for (const auto *label : dialog->findChildren<QLabel *>()) {
            if (label->isVisible() && label->text().contains("No compatible slot"))
                fprintf(stderr, "smoke: note: %s\n", qPrintable(label->text().replace('\n', " / ")));
        }
    }

    /* Picks the kind of drive, then accepts the dialog that adds it. */
    bool acceptOpened()
    {
        auto *modal = QApplication::activeModalWidget();
        auto *box   = modal && modal != dialog ? modal->findChild<QDialogButtonBox *>() : nullptr;
        auto *ok    = box ? box->button(QDialogButtonBox::Ok) : nullptr;
        if (modal && refusing) {
            auto *list = modal->findChild<QListWidget *>();
            if (modal->objectName() == "expansionTreePicker" && !list->findItems(adding, Qt::MatchContains).isEmpty())
                fail(adding + " is offered, but must not be");
            qobject_cast<QDialog *>(modal)->reject();
            return true;
        }
        if (modal && modal->objectName() == "expansionTreePicker") {
            auto      *list  = modal->findChild<QListWidget *>();
            const auto found = list->findItems(adding, Qt::MatchContains);
            if (found.isEmpty())
                fail("Add does not offer " + adding);
            list->setCurrentItem(found.first());
            offered = found.first()->icon().pixmap(16, 16).toImage();
        }
        if (!ok || !ok->isEnabled())
            return false;
        ok->click();
        return true;
    }

    /* Clicks Add, and waits for the menu and dialogs it opens to be done with. */
    void clickAdd()
    {
        auto *add = dialog->findChild<QPushButton *>("expansionTreeAdd");
        if (add->menu())
            add->showMenu();
        else
            add->click();
        settle();
        while (QApplication::activePopupWidget())
            QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
        settle();
    }

    /* Takes an entry of the open menu as the keyboard does. */
    static void press(QMenu *menu, QAction *action, int key)
    {
        menu->setActiveAction(action);
        QCoreApplication::postEvent(menu, new QKeyEvent(QEvent::KeyPress, key, Qt::NoModifier));
    }

    /* What a menu offers, with the categories opened. */
    static QList<QAction *> entriesOf(const QMenu *menu)
    {
        QList<QAction *> list;
        for (auto *action : menu->actions()) {
            if (action->menu())
                list += entriesOf(action->menu());
            else if (!action->isSeparator() && action->text() != "More…")
                list.append(action);
        }
        return list;
    }

    /* Picks what to add from the menu of the Add button, and from the
       category it is in once that is open. */
    void pickFromMenu(QMenu *menu)
    {
        const auto *add = dialog->findChild<QPushButton *>("expansionTreeAdd");
        if (!inContext && menu->geometry().intersects(QRect(add->mapToGlobal(QPoint()), add->size())))
            fail("the menu covers the Add button");
        QAction *found = nullptr;
        for (auto *action : entriesOf(menu)) {
            if (!found && action->text().contains(adding, Qt::CaseInsensitive))
                found = action;
        }
        if (refusing) {
            if (found)
                fail(adding + " is offered, but must not be");
            menu->close();
            return;
        }
        if (!found)
            fail("Add does not offer " + adding);
        offered = found->icon().pixmap(16, 16).toImage();
        if (menu->actions().contains(found)) {
            press(menu, found, Qt::Key_Return);
            return;
        }
        for (auto *action : menu->actions()) {
            if (action->menu() && entriesOf(action->menu()).contains(found))
                press(menu, action, Qt::Key_Right);
        }
    }

    /* The menu of the Add button and the dialog of a double-click offer the
       same for the selected node. */
    void compareChoices(const QString &name)
    {
        QStringList lists[2];
        for (const bool menu : { true, false }) {
            choices.clear();
            if (menu)
                clickAdd();
            else
                emit tree->itemActivated(tree->currentItem(), 0);
            settle();
            closeOpened();
            settle();
            lists[menu] = choices;
            lists[menu].sort();
        }
        choices.clear();
        /* From another node, as the menu must not depend on the last one. */
        const auto node = nodeOf(tree->currentItem());
        tree->setCurrentItem(tree->topLevelItem(0));
        settle();
        openMenu(find(node));
        const bool shared = dialog->findChild<QPushButton *>("expansionTreeAdd")->menu();
        for (const auto &choice : lists[1]) {
            if (shared && !choices.contains(choice))
                fail(name + ": the context menu does not offer " + choice);
        }
        if (lists[0] != lists[1])
            fail(name + ": the menu offers " + lists[1].join(", ") + "; the dialog " + lists[0].join(", "));
        fprintf(stderr, "smoke: %s offers %d\n", qPrintable(name), int(lists[0].size()));
    }

    /* Picks a new hard disk for the last free place, then cancels it: the
       same place must stay selected and in view. */
    void cancelDrive()
    {
        QTreeWidgetItem *item = nullptr;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            if ((*it)->text(0).startsWith("IDE ") && (*it)->text(1) == "Empty")
                item = *it;
        }
        if (!item)
            return;
        const auto node = nodeOf(item);
        tree->setCurrentItem(item);
        settle();
        cancelling = true;
        clickAdd();
        if (cancelling)
            fail("no hard disk dialog to cancel");
        if (!tree->currentItem() || nodeOf(tree->currentItem()) != node)
            fail("cancelling a drive loses the selection");
        if (!tree->viewport()->rect().intersects(tree->visualItemRect(tree->currentItem())))
            fail("cancelling a drive scrolls the tree away");
    }

    /* A right-click selects the node and asks for its menu at once. */
    void openMenu(QTreeWidgetItem *item)
    {
        tree->setCurrentItem(item);
        tree->scrollToItem(tree->currentItem());
        emit tree->customContextMenuRequested(tree->visualItemRect(tree->currentItem()).center());
        settle();
    }

    /* The context menu of every node, in both views. */
    void menuAll(const QString &machine)
    {
        for (const int view : { 0, 1 }) {
            views->setCurrentIndex(view);
            settle();
            menus = 0;
            for (const auto &node : nodes()) {
                if (auto *item = find(node))
                    openMenu(item);
            }
            if (menus < 5)
                fail(QString("%1: only %2 context menus").arg(machine).arg(menus));
            fprintf(stderr, "smoke: %d context menus on %d nodes\n", menus, int(nodes().size()));
        }
        views->setCurrentIndex(0);
        settle();
    }

    /* Takes the drive of this place out again from its context menu. */
    void removeDrive(const QString &place)
    {
        QTreeWidgetItem *item = nullptr;
        for (QTreeWidgetItemIterator it(tree); *it && !item; ++it) {
            if ((*it)->text(0).startsWith(place))
                item = *it;
        }
        removing = true;
        openMenu(item);
        if (removing)
            fail("no context menu to remove " + place);
        item = tree->currentItem();
        if (!item || !item->text(0).startsWith(place) || item->text(1) != "Empty")
            fail("removing " + place + " left " + (item ? item->text(0) + " | " + item->text(1) : "nothing"));
        fprintf(stderr, "smoke: removed %s\n", qPrintable(place));
    }

    /* What is in a place: its value, and the device one level down. */
    QString valueOf(const QString &name) const
    {
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            if ((*it)->text(0) == name)
                return (*it)->text(1) + ((*it)->childCount() ? " > " + (*it)->child(0)->text(0) : QString());
        }
        return "-";
    }

    /* Both views tell the same: each device of the categories is among the
       connections with the same icon, and each thing that ends a branch
       there, unless greyed as empty, has a category. */
    void checkViews(const QString &machine)
    {
        const auto image = [](const QTreeWidgetItem *item) { return item->icon(0).pixmap(16, 16).toImage(); };
        QHash<Node, QImage>  icons;
        QHash<Node, QString> ends;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            const bool grey = (*it)->foreground(1).style() != Qt::NoBrush;
            icons.insert(nodeOf(*it), grey ? QImage() : image(*it));
            if (!(*it)->childCount() && !grey)
                ends.insert(nodeOf(*it), (*it)->text(0) + " | " + (*it)->text(1));
        }
        views->setCurrentIndex(1);
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            if (!(*it)->parent()) {
                if ((*it)->icon(0).isNull())
                    fail(QString("%1: no icon for the category %2").arg(machine, (*it)->text(0)));
                continue;
            }
            const auto node = nodeOf(*it);
            if (!icons.contains(node))
                fail(QString("%1: %2 is only in the categories").arg(machine, (*it)->text(0)));
            if (!icons.value(node).isNull() && icons.value(node) != image(*it))
                fail(QString("%1: %2 has another icon in the categories").arg(machine, (*it)->text(0)));
            ends.remove(node);
        }
        views->setCurrentIndex(0);
        if (!ends.isEmpty())
            fail(QString("%1: %2 is in no category").arg(machine, ends.cbegin().value()));
    }

    /* The entry whose name ends so has this icon of the settings pages. */
    void checkIcon(const QString &place, const QString &name)
    {
        const auto expected = QIcon(":/settings/qt/icons/" + name + ".ico").pixmap(16, 16).toImage();
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            if (!(*it)->text(0).endsWith(place))
                continue;
            if (expected.isNull() || (*it)->icon(0).pixmap(16, 16).toImage() != expected)
                fail(QString("%1 has not the icon %2").arg(place, name));
            return;
        }
        fail("no entry " + place);
    }

    /* Plugs a device into a port, or the USB, by double-clicking it or its
       Add, and looks for it in the entry named. */
    void plug(const QString &port, const QString &what, const QString &entry, const QString &shown)
    {
        QTreeWidgetItem *item = nullptr;
        for (QTreeWidgetItemIterator it(tree); *it && !item; ++it) {
            if ((*it)->text(0) == port)
                item = *it;
        }
        if (!item)
            fail("no port " + port);
        tree->setCurrentItem(item);
        settle();
        if (what == "None") {
            dialog->findChild<QPushButton *>("expansionTreeRemove")->click();
            settle();
            if (valueOf(port) != "Empty")
                fail("Remove leaves " + port + " | " + valueOf(port));
            return;
        }
        if (valueOf(port) == "Empty")
            compareChoices(port);
        refusing  = what.startsWith('!');
        adding    = refusing ? what.mid(1) : what;
        auto *add = dialog->findChild<QPushButton *>("expansionTreeAdd");
        if (add->isEnabled())
            clickAdd();
        else if (valueOf(port) == "Empty")
            fail("Add is grey on the free " + port);
        else
            emit tree->itemActivated(tree->currentItem(), 0);
        settle();
        adding.clear();
        if (!valueOf(entry).contains(shown.isEmpty() ? what : shown, Qt::CaseInsensitive))
            fail(QString("plugging %1 into %2 left %3 | %4").arg(what, port, entry, valueOf(entry)));
        for (QTreeWidgetItemIterator it(tree); *it && !refusing; ++it) {
            const bool device = (*it)->text(0).contains(what, Qt::CaseInsensitive) && !(*it)->childCount();
            if (device && (*it)->icon(0).pixmap(16, 16).toImage() != offered)
                fail((*it)->text(0) + " was offered with another icon");
        }
        refusing = false;
        fprintf(stderr, "smoke: plugged %s | %s\n", qPrintable(entry), qPrintable(valueOf(entry)));
    }

    /* Takes out whatever the Remove button does, one by one. */
    void removeAll()
    {
        auto       *button = dialog->findChild<QPushButton *>("expansionTreeRemove");
        const auto  text   = [this] {
            auto *item = tree->currentItem();
            return item ? item->text(0) + " | " + item->text(1) : QString();
        };
        QSet<Node> refused; // A card that must go after others says so.
        int        removed = 0;
        for (bool again = true; again;) {
            again = false;
            for (const auto &node : nodes()) {
                auto *item = find(node);
                if (!item || refused.contains(node))
                    continue;
                /* A device on a serial or parallel port by its own entry, on
                   the others by the port. */
                const auto name = item->text(0);
                if ((name.startsWith("COM") || name.startsWith("LPT")) && item->childCount())
                    item = item->child(0);
                tree->setCurrentItem(item);
                settle();
                if (!button->isEnabled())
                    continue;
                const auto before = text();
                const int  asked  = opened;
                button->click();
                settle();
                if (opened != asked) {
                    refused.insert(node);
                    continue;
                }
                if (text() == before)
                    fail("Remove leaves " + before);
                fprintf(stderr, "smoke: removed %s, left %s\n", qPrintable(before), qPrintable(text()));
                again = ++removed < 200;
                if (!again)
                    fail("Remove goes on forever");
                break;
            }
        }
        fprintf(stderr, "smoke: %d removed, %d refused\n", removed, int(refused.size()));
        if (qEnvironmentVariableIsSet("SMOKE_VERBOSE"))
            dump();
    }

    /* Adds a drive to the free place of this name with the Add button. */
    void addDrive(const QString &place, const QString &what)
    {
        QTreeWidgetItem *item = nullptr;
        for (QTreeWidgetItemIterator it(tree); *it && !item; ++it) {
            if ((*it)->text(0).startsWith(place))
                item = *it;
        }
        if (!item)
            fail("no place " + place);
        const QString before = item->text(1);
        tree->setCurrentItem(item);
        settle();
        auto *add = dialog->findChild<QPushButton *>("expansionTreeAdd");
        if (!add || !add->isEnabled())
            fail("Add is off on " + place);
        compareChoices(place);
        adding = what;
        /* A drive from the context menu, the rest from the button. */
        if (what == "CD-ROM") {
            inContext = true;
            openMenu(tree->currentItem());
            settle();
            inContext = false;
        } else
            clickAdd();
        adding.clear();
        settle();
        item = tree->currentItem();
        if (!item || !item->text(0).startsWith(place) || item->text(1) == before)
            fail(QString("%1: adding %2 left %3").arg(place, what, item ? item->text(0) + " | " + item->text(1) : "nothing"));
        fprintf(stderr, "smoke: added %s | %s\n", qPrintable(item->text(0)), qPrintable(item->text(1)));
    }

    /* Add on every category heading that has it opens something. */
    void addToCategories()
    {
        views->setCurrentIndex(1);
        settle();
        QStringList names;
        for (int i = 0; i < tree->topLevelItemCount(); i++)
            names.append(tree->topLevelItem(i)->text(0));
        auto *add = dialog->findChild<QPushButton *>("expansionTreeAdd");
        for (const auto &name : names) {
            const auto found = tree->findItems(name, Qt::MatchExactly);
            if (found.isEmpty())
                fail("category went away: " + name);
            tree->setCurrentItem(found.first());
            settle();
            if (!add->isEnabled())
                continue;
            const int before = opened + menus;
            clickAdd();
            settle();
            closeOpened();
            settle();
            if (opened + menus == before)
                fail("Add opens nothing for " + name);
        }
        views->setCurrentIndex(0);
        settle();
    }

    /* Closes what a double-click opened, modal or not. */
    void closeOpened()
    {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (menu && removing) {
            for (auto *action : menu->actions()) {
                if (QString(action->text()).remove('&').startsWith("Remove") && action->isEnabled()) {
                    removing = false;
                    press(menu, action, Qt::Key_Return);
                    return;
                }
            }
            fail("no Remove in the context menu");
        }
        if (menu && !adding.isEmpty()) {
            pickFromMenu(menu);
            return;
        }
        if (menu && cancelling) {
            press(menu, menu->actions().constFirst(), Qt::Key_Return);
            return;
        }
        if (menu) {
            menus++;
            choices.clear();
            for (const auto *action : entriesOf(menu))
                choices.append(QString(action->text()).replace("&&", "&"));
        }
        if (!adding.isEmpty() && acceptOpened())
            return;
        if (cancelling && QApplication::activeModalWidget())
            cancelling = false;
        for (auto *widget : QApplication::topLevelWidgets()) {
            auto *other = qobject_cast<QDialog *>(widget);
            if (other && other != dialog && other->isVisible()) {
                if (other->objectName() == "expansionPicker") {
                    auto *search = other->findChild<QLineEdit *>("expansionSearch");
                    auto *cards  = other->findChild<QTreeWidget *>("expansionCompatibleCards");
                    auto *apply  = other->findChild<QAbstractButton *>("expansionApply");
                    auto *groups = other->findChild<QListWidget *>("expansionCategories");
                    if (!search || !cards || !apply || !groups)
                        fail("missing card picker controls");
                    if (groups->count() > 1)
                        groups->setCurrentRow(1);
                    const int count = cards->topLevelItemCount();
                    if (!count)
                        fail("the card picker opens with no card to pick");
                    if (auto *group = groups->currentItem())
                        group->setText("Renamed category");
                    search->setText("__no_such_card__");
                    if (cards->topLevelItemCount() || apply->isEnabled())
                        fail("empty search results still allow a card selection");
                    search->clear();
                    if (cards->topLevelItemCount() != count)
                        fail("clearing the search changed the compatible card list");
                }
                if (other->objectName() == "expansionTreePicker") {
                    QSet<QString> names;
                    auto         *list = other->findChild<QListWidget *>();
                    for (int i = 0; i < list->count(); i++) {
                        if (names.contains(list->item(i)->text()))
                            fail("offered twice: " + list->item(i)->text());
                        names.insert(list->item(i)->text());
                        const auto name = list->item(i)->text(); // The USB always has room, and is a heading too.
                        if (other->windowTitle() == "Which port?" && valueOf(name).contains(" > ")
                            && !name.contains("keyboard", Qt::CaseInsensitive) && name != "USB")
                            fail("a port in use is offered: " + list->item(i)->text());
                    }
                    choices = names.values();
                }
                opened++;
                other->reject();
            }
        }
        if (auto *popup = QApplication::activePopupWidget())
            popup->close();
    }

    void checkTree(const QString &machine) const
    {
        if (tree->topLevelItemCount() < 1)
            fail(machine + ": empty tree");
        if (views->currentIndex() != 0)
            return;
        if (tree->topLevelItemCount() != 1)
            fail(machine + ": more than one root");
        if (tree->topLevelItem(0)->childCount() < 1)
            fail(machine + ": nothing under the machine");
        QSet<Node> seen;
        for (const auto &node : nodes()) {
            if (seen.contains(node))
                fail(QString("%1: board %2 row %3 is there twice").arg(machine).arg(node.first).arg(node.second));
            seen.insert(node);
        }
    }

    /* Selects every node in both views, with and without empty slots. */
    void walk(const QString &machine)
    {
        for (int pass = 0; pass < 4; pass++) {
            views->setCurrentIndex(pass % 2);
            hideEmpty->setChecked(pass >= 2);
            settle();
            checkTree(machine);
            for (const auto &node : nodes()) {
                auto *item = find(node);
                if (!item)
                    fail(QString("%1: board %2 row %3 went away").arg(machine).arg(node.first).arg(node.second));
                tree->setCurrentItem(item);
                settle();
                if (!tree->currentItem())
                    fail(QString("%1: board %2 row %3 loses the selection").arg(machine).arg(node.first).arg(node.second));
                if (views->currentIndex() == 0 && nodeOf(tree->currentItem()) != node)
                    fail(QString("%1: selecting board %2 row %3 lands on board %4 row %5")
                             .arg(machine).arg(node.first).arg(node.second)
                             .arg(nodeOf(tree->currentItem()).first).arg(nodeOf(tree->currentItem()).second));
            }
        }
        views->setCurrentIndex(0);
        hideEmpty->setChecked(false);
        settle();
        checkViews(machine);
    }

    /* Every category heading opens something; the buses only a card picker,
       if there is a slot free. */
    void activateCategories(const QString &machine)
    {
        views->setCurrentIndex(1);
        settle();
        QStringList names;
        for (int i = 0; i < tree->topLevelItemCount(); i++)
            names.append(tree->topLevelItem(i)->text(0));
        for (const auto &name : names) {
            const auto found = tree->findItems(name, Qt::MatchExactly);
            if (found.isEmpty())
                fail("category went away: " + name);
            tree->setCurrentItem(found.first());
            settle();
            const int before = opened;
            emit tree->itemActivated(tree->currentItem(), 0);
            settle();
            closeOpened();
            settle();
            if (opened == before && name != "Buses and bridges")
                fail(machine + ": nothing opens for the category " + name);
        }
        views->setCurrentIndex(0);
        settle();
    }

    /* Double-clicks every node, and closes what opens. */
    void activateAll(const QString &machine)
    {
        for (const auto &node : nodes()) {
            if (auto *item = find(node)) {
                tree->setCurrentItem(item);
                settle();
            }
            const int  before = opened;
            QString    name;
            if (auto *item = find(node)) {
                name = item->text(0);
                emit tree->itemActivated(item, 0);
            }
            settle();
            closeOpened();
            settle();
            if (opened == before)
                fprintf(stderr, "smoke: opens nothing: %s\n", qPrintable(name));
            if (opened == before && (name == "Coprocessor" || name == "Weitek socket" || name.startsWith("Onboard ")
                                     || name.startsWith("MIDI ")) && !name.startsWith("Onboard controller"))
                fail(QString("%1: %2 opens nothing").arg(machine, name));
            if (!dialog || !dialog->isVisible())
                fail(QString("%1: opening board %2 row %3 closed Settings").arg(machine).arg(node.first).arg(node.second));
        }
        checkTree(machine);
    }

    void run()
    {
        QElapsedTimer time;
        time.start();
        /* Modal dialogs run in a loop of their own: closed from a timer. */
        QTimer closer;
        QObject::connect(&closer, &QTimer::timeout, [this] {
            auto *modal = QApplication::activeModalWidget();
            if ((modal && modal != dialog) || QApplication::activePopupWidget())
                closeOpened();
        });
        closer.start(20);

        auto *types    = dialog->findChild<QComboBox *>("comboBoxMachineType");
        auto *machines = dialog->findChild<QComboBox *>("comboBoxMachine");
        if (!types || !machines)
            fail("no machine lists");
        const QString first = machines->currentText();
        if (qEnvironmentVariableIsSet("SMOKE_VERBOSE"))
            dump();
        if (qEnvironmentVariableIsSet("SMOKE_VERBOSE")) {
            views->setCurrentIndex(1);
            settle();
            fprintf(stderr, "smoke: by category\n");
            dump();
            views->setCurrentIndex(0);
            settle();
        }
        notes();
        walk(first);
        activateAll(first);
        activateCategories(first);
        menuAll(first);
        addToCategories();
        cancelDrive();
        for (const auto &add : qEnvironmentVariable("SMOKE_ADD").split(';', Qt::SkipEmptyParts)) {
            addDrive(add.section('=', 0, 0), add.section('=', 1));
            removeDrive(add.section('=', 0, 0));
        }
        for (const auto &step : qEnvironmentVariable("SMOKE_PLUG").split(';', Qt::SkipEmptyParts))
            plug(step.section('=', 0, 0), step.section('=', 1, 1), step.section('=', 2, 2), step.section('=', 3));
        for (const auto &name : qEnvironmentVariable("SMOKE_CONTROLS").split(';', Qt::SkipEmptyParts)) {
            if (!dialog->findChild<QWidget *>(name))
                fail("the tree looks for a control that is gone: " + name);
        }
        for (const auto &icon : qEnvironmentVariable("SMOKE_ICONS").split(';', Qt::SkipEmptyParts))
            checkIcon(icon.section('=', 0, 0), icon.section('=', 1));
        checkViews(first);
        if (!qEnvironmentVariableIsSet("SMOKE_SAVE"))
            removeAll();
        checkViews(first);
        fprintf(stderr, "smoke: %s: %d nodes, %d dialogs\n", qPrintable(first), int(nodes().size()), opened);

        /* Then other machines in the same dialog: every nth, from an offset. */
        const int step   = qEnvironmentVariableIntValue("SMOKE_STEP");
        const int offset = qEnvironmentVariableIntValue("SMOKE_OFFSET");
        int       index = 0, done = 0;
        for (int t = 0; step > 0 && t < types->count(); t++) {
            types->setCurrentIndex(t);
            settle();
            for (int m = 0; m < machines->count(); m++) {
                if (index++ % step != offset)
                    continue;
                machines->setCurrentIndex(m);
                settle();
                if (qEnvironmentVariableIsSet("SMOKE_VERBOSE"))
                    fprintf(stderr, "smoke: %s\n", qPrintable(machines->currentText()));
                walk(machines->currentText());
                done++;
            }
        }
        closer.stop();
        fprintf(stderr, "smoke: %d more machines, %lld ms\n", done, (long long) time.elapsed());

        QObject::connect(qApp, &QCoreApplication::aboutToQuit, [] { fflush(nullptr); });
        fprintf(stderr, "smoke: PASS, closing\n");
        /* main() returns 0 after this. */
        if (qEnvironmentVariableIsSet("SMOKE_SAVE"))
            dialog->accept();
        else
            dialog->reject();
    }
};

void
start()
{
    auto *timer = new QTimer(qApp);
    QObject::connect(timer, &QTimer::timeout, [timer] {
        for (auto *widget : QApplication::topLevelWidgets()) {
            auto *dialog = qobject_cast<QDialog *>(widget);
            if (!dialog || !dialog->isVisible() || !dialog->findChild<QWidget *>("settingsExpansion"))
                continue;
            static Smoke smoke;
            smoke.dialog    = dialog;
            smoke.tree      = dialog->findChild<QTreeWidget *>("expansionTree");
            smoke.views     = dialog->findChild<QComboBox *>("expansionTreeView");
            smoke.hideEmpty = dialog->findChild<QCheckBox *>("expansionTreeHideEmpty");
            timer->stop();
            if (!smoke.tree || !smoke.views || !smoke.hideEmpty)
                fail("Settings has no device tree");
            smoke.run();
            return;
        }
    });
    timer->start(100);
}

}

Q_COREAPP_STARTUP_FUNCTION(start)
