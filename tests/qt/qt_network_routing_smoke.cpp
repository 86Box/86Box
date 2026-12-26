/*
 * 86Box    Smoke test of Routing > Network, run inside the real Settings dialog.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Linux LD_PRELOAD helper: see qt_network_routing_smoke.py. It draws the
 * cables with the mouse, and checks the controls of the Network page.
 */
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QGraphicsItem>
#include <QKeyEvent>
#include <QGraphicsView>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QContextMenuEvent>

#include <cstdio>
#include <cstdlib>

namespace {
constexpr int NoneType = 0, Slirp = 1, PCap = 2, LocalSwitch = 5; /* NET_TYPE_* */

[[noreturn]] void
fail(const QString &what)
{
    fprintf(stderr, "smoke: FAIL: %s\n", qPrintable(what));
    fflush(nullptr);
    _Exit(1);
}

struct Smoke {
    QDialog       *dialog;
    QWidget       *page = nullptr;
    QGraphicsView *view = nullptr;

    void check(bool ok, const QString &what)
    {
        if (!ok)
            fail(what);
        fprintf(stderr, "smoke: ok: %s\n", qPrintable(what));
    }

    void settle()
    {
        for (int i = 0; i < 4; i++)
            QApplication::processEvents();
    }

    void open()
    {
        dialog->findChild<QPushButton *>("expansionRouting")->click();
        settle();
        page = dialog->findChild<QWidget *>("networkRouting");
        if (!page)
            fail("no Network tab");
        auto *tabs = dialog->findChild<QTabWidget *>("routingTypes");
        for (int i = 0; i < tabs->count(); i++)
            if (tabs->widget(i)->isAncestorOf(page))
                tabs->setCurrentIndex(i);
        view = page->findChild<QGraphicsView *>();
        settle();
    }

    /* A block, by a line of its tooltip: its name or where it is. */
    QGraphicsItem *find(const QString &line)
    {
        for (auto *item : view->scene()->items())
            if (!item->toolTip().contains(QStringLiteral(" → ")))
                for (const auto &text : item->toolTip().split('\n'))
                    if (text.section(QStringLiteral(" · "), 0, 0) == line)
                        return item;
        return nullptr;
    }

    QGraphicsItem *block(const QString &line)
    {
        auto *item = find(line);
        if (!item)
            fail("no block " + line);
        return item;
    }

    QGraphicsSimpleTextItem *link()
    {
        for (auto *item : block("PCap")->childItems())
            if (auto *text = qgraphicsitem_cast<QGraphicsSimpleTextItem *>(item))
                return text;
        return nullptr;
    }

    int rows() { return int(block("PCap")->boundingRect().height() - 4 - 62) / 20 - (link() != nullptr); }

    void clickLink()
    {
        const auto position = view->mapFromScene(link()->sceneBoundingRect().center());
        mouse(QEvent::MouseButtonPress, position, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, position, Qt::LeftButton, Qt::NoButton);
        settle();
    }

    QPoint at(const QString &name, const QPointF &offset)
    {
        const auto position = block(name)->pos() + offset;
        view->ensureVisible(QRectF(position, QSizeF(1, 1)));
        return view->mapFromScene(position);
    }

    void mouse(QEvent::Type type, const QPoint &position, Qt::MouseButton button, Qt::MouseButtons buttons)
    {
        QMouseEvent event(type, position, view->viewport()->mapToGlobal(position), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &event);
    }

    /* An input of a host box; row -1 for one without a list. */
    QPoint input(const QString &host, int row = -1)
    {
        return at(host, row < 0 ? QPointF(0, 31) : QPointF(0, 62 + row * 20));
    }

    /* From the card to an input. */
    void drag(const QString &card, const QString &host, int row = -1)
    {
        const auto target = view->mapToScene(input(host, row));
        /* This can scroll again, so the input is looked up after it. */
        const auto from = at(card, QPointF(block(card)->boundingRect().right() - 11, 31));
        drag(from, view->mapFromScene(target));
    }

    void drag(const QPoint &from, const QPoint &to, bool escape = false)
    {
        mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        if (escape)
            key(Qt::Key_Escape);
        mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        settle();
    }

    void key(int code)
    {
        view->setFocus();
        for (auto type : { QEvent::ShortcutOverride, QEvent::KeyPress, QEvent::KeyRelease }) {
            QKeyEvent event(type, code, Qt::NoModifier);
            QApplication::sendEvent(view, &event);
        }
        settle();
    }

    /* The cables, and a point on one of them. */
    QList<QGraphicsPathItem *> wires()
    {
        QList<QGraphicsPathItem *> found;
        for (auto *item : view->scene()->items())
            if (auto *path = qgraphicsitem_cast<QGraphicsPathItem *>(item); path && !path->toolTip().isEmpty())
                found.append(path);
        return found;
    }

    QPoint on(const QGraphicsPathItem *wire)
    {
        /* A short one can only be taken by its end. */
        const auto position = wire->path().pointAtPercent(wire->path().length() < 60 ? 1 : .4);
        view->ensureVisible(QRectF(position, QSizeF(1, 1)));
        return view->mapFromScene(position);
    }

    QPoint empty()
    {
        const auto rect = view->viewport()->rect();
        return { rect.width() - 16, rect.height() - 8 }; /* Right of every block. */
    }

    /* The same on another tab, on each of its pages. That of a video card to its monitor stays. */
    void pullOnTab(int tab)
    {
        auto *tabs = dialog->findChild<QTabWidget *>("routingTypes");
        tabs->setCurrentIndex(tab);
        settle();
        for (auto *half : tabs->currentWidget()->findChildren<QGraphicsView *>()) {
            view            = half;
            const auto name = tabs->tabText(tab) + ", " + view->accessibleName();
            const auto pull = [this](bool monitor, bool escape) {
                for (auto *wire : wires())
                    if (monitor == (wire->toolTip().endsWith("→ Main monitor") || wire->toolTip().contains("slot is empty"))) {
                        drag(on(wire), empty(), escape);
                        return true;
                    }
                return false;
            };
            const int before = int(wires().size());
            if (pull(true, false))
                check(int(wires().size()) == before, name + ": a video card stays on its monitor");
            if (!pull(false, true)) {
                fprintf(stderr, "smoke: no cable to pull: %s\n", qPrintable(name));
                continue;
            }
            check(int(wires().size()) == before, name + ": Esc leaves the cable");
            pull(false, false);
            check(int(wires().size()) == before - 1, name + ": a cable is pulled off");
        }
    }

    /* Choose an action of the context menu, or tell that it is not there. */
    bool menu(const QString &name, const QString &action)
    {
        bool   found = false;
        QTimer chooser;
        QObject::connect(&chooser, &QTimer::timeout, [&] {
            auto *popup = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!popup)
                return;
            chooser.stop();
            for (auto *item : popup->actions())
                if (item->text() == action) {
                    found = true;
                    item->trigger();
                }
            popup->close();
        });
        chooser.start(10);
        const auto position = at(name, QPointF(70, 15));
        QContextMenuEvent event(QContextMenuEvent::Mouse, position, view->viewport()->mapToGlobal(position));
        QApplication::sendEvent(view->viewport(), &event);
        settle();
        return found;
    }

    QComboBox *combo(const QString &name) { return dialog->findChild<QComboBox *>(name); }
    int        type(int card) { return combo(QString("comboBoxNet%1").arg(card))->currentData().toInt(); }
    QString    intf(int card) { return combo(QString("comboBoxIntf%1").arg(card))->currentText(); }

    /* Routing… in the menu of a node of the device tree. */
    bool routes(QTreeWidget *tree, QTreeWidgetItem *item, bool choose)
    {
        bool   found = false;
        QTimer chooser;
        QObject::connect(&chooser, &QTimer::timeout, [&] {
            auto *popup = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!popup)
                return;
            chooser.stop();
            for (auto *action : popup->actions())
                if (action->text() == QStringLiteral("Routing…")) {
                    found = true;
                    if (choose) {
                        popup->setActiveAction(action);
                        QKeyEvent key(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                        QApplication::sendEvent(popup, &key);
                        return;
                    }
                }
            popup->close();
        });
        tree->setCurrentItem(item);
        tree->scrollToItem(item);
        settle();
        chooser.start(10);
        emit tree->customContextMenuRequested(tree->visualItemRect(item).center());
        settle();
        return found;
    }

    void fromTree()
    {
        auto *tree = dialog->findChild<QTreeWidget *>("expansionTree");
        if (!tree)
            fail("no device tree");
        const auto node = [&](const QString &text) {
            QTreeWidgetItem *last = nullptr; // The device, below its port.
            for (QTreeWidgetItemIterator it(tree); *it; ++it)
                if ((*it)->text(0).contains(text) || (*it)->text(1).contains(text))
                    last = *it;
            if (!last)
                fail("not in the tree: " + text);
            return last;
        };
        for (const QString name : { "RTL8029AS", "Parallel Line Internet Protocol", "Hayes", "TE100-PC16" }) {
            check(routes(tree, node(name), true), name + ": Routing… in the device tree");
            auto *tabs = dialog->findChild<QTabWidget *>("routingTypes");
            check(tabs && tabs->isVisible() && tabs->tabText(tabs->currentIndex()) == "Network", name + ": it opens the Network tab");
            tabs->setCurrentIndex(0);
            tabs->window()->close();
            settle();
        }
        for (const QString name : { "COM1", "COM2", "LPT1", "Socket B", "PC Card bridge" })
            check(!routes(tree, node(name), false), name + ": no Routing…, as it is no network card or modem");
    }

    void run()
    {
        fromTree();
        open();
        auto       *status = page->findChild<QLabel *>("routingActionStatus");
        const auto  names  = qEnvironmentVariable("SMOKE_INTERFACES").split('\n');

        check(rows() == 2 && link() && link()->text() == "Show all", "two host interfaces, the others behind Show all");
        drag("Card 1", "PCap", 1);
        check(type(1) == PCap && intf(1) == names[1], "a cable to PCap sets the page");
        clickLink();
        check(rows() == names.size(), "Show all lists every interface");
        drag("Card 1", "PCap", int(names.size()) - 1);
        check(intf(1) == names.last(), "a cable to the last interface");
        if (qEnvironmentVariableIsSet("SMOKE_SHOT"))
            dialog->findChild<QTabWidget *>("routingTypes")->grab().save(qEnvironmentVariable("SMOKE_SHOT"));
        clickLink();
        check(rows() == 2, "the connected interface and one more");

        drag("Card 2", "PCap", 0);
        check(type(2) == Slirp && status->isVisible(), "PLIP takes SLiRP only");
        drag("COM2", "Local Switch");
        check(status->isVisible(), "a modem stays on SLiRP");
        check(!menu("COM2", "Disconnect"), "a modem has no Disconnect");
        check(menu("Card 2", "Disconnect") && type(2) == NoneType, "Disconnect is the Null Driver");
        drag("Card 2", "SLiRP");
        check(type(2) == Slirp, "and SLiRP again");
        drag("Socket A", "Local Switch");

        /* The other way: from the page to the tab. */
        combo("comboBoxNet1")->setCurrentIndex(combo("comboBoxNet1")->findData(LocalSwitch));
        open();
        check(rows() == 2 && menu("Card 1", "Disconnect") && type(1) == NoneType, "the tab follows the page");
        drag("Card 1", "PCap", 1);
        combo("comboBoxNIC3")->setCurrentIndex(1);
        open();
        check(find("Card 3") != nullptr, "a card added on the page is in the tab");
        combo("comboBoxNIC3")->setCurrentIndex(0);
        open();
        check(find("Card 3") == nullptr, "and gone when it is taken out");

        /* Pulling a cable off, by its end and by the cable. */
        drag(input("PCap", 1), empty(), true);
        check(type(1) == PCap, "Esc puts a cable back");
        drag(input("PCap", 1), empty());
        check(type(1) == NoneType, "a cable is pulled off by its end");
        drag("Card 1", "PCap", 1);
        drag(input("PCap", 1), input("PCap", 0));
        check(type(1) == PCap && intf(1) == names[0], "a cable moves to another input");
        drag("Card 1", "SLiRP");
        drag(input("SLiRP"), empty());
        check(type(1) == Slirp && type(2) == Slirp, "of several cables on an input none is taken");
        for (auto *wire : wires())
            if (wire->toolTip().contains("Realtek")) {
                const auto position = on(wire);
                drag(position, position);
                break;
            }
        key(Qt::Key_Delete);
        check(type(1) == NoneType && type(2) == Slirp, "Delete takes the selected cable off");
        for (auto *wire : wires())
            if (wire->toolTip().contains("Modem")) {
                drag(on(wire), empty());
                break;
            }
        check(int(wires().size()) == 3, "the cable of a modem stays");
        drag("Card 1", "PCap", 1);
        if (!qEnvironmentVariableIsSet("SMOKE_SAVE")) {
            for (int tab = 0; tab < 3; tab++)
                pullOnTab(tab);
        }

        fprintf(stderr, "smoke: PASS\n");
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
            if (!dialog || !dialog->isVisible() || !dialog->findChild<QPushButton *>("expansionRouting"))
                continue;
            timer->stop();
            static Smoke smoke;
            smoke.dialog = dialog;
            smoke.run();
            return;
        }
    });
    timer->start(100);
}
}

Q_COREAPP_STARTUP_FUNCTION(start)
