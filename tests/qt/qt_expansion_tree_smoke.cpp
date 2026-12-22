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
#include <QElapsedTimer>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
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

    /* Closes what a double-click opened, modal or not. */
    void closeOpened()
    {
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
                    if (auto *group = groups->currentItem())
                        group->setText("Renamed category");
                    search->setText("__no_such_card__");
                    if (cards->topLevelItemCount() || apply->isEnabled())
                        fail("empty search results still allow a card selection");
                    search->clear();
                    if (cards->topLevelItemCount() != count)
                        fail("clearing the search changed the compatible card list");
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
    }

    /* Double-clicks every node, and closes what opens. */
    void activateAll(const QString &machine)
    {
        for (const auto &node : nodes()) {
            if (auto *item = find(node)) {
                tree->setCurrentItem(item);
                settle();
            }
            if (auto *item = find(node))
                emit tree->itemActivated(item, 0);
            settle();
            closeOpened();
            settle();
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
        walk(first);
        activateAll(first);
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
        dialog->reject(); // main() returns 0 after this.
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
