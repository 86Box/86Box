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
#include <QGraphicsView>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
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
        dialog->findChild<QTabWidget *>("routingTypes")->setCurrentWidget(page);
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

    /* From the card to an input of the host box; row -1 for one without a list. */
    void drag(const QString &card, const QString &host, int row = -1)
    {
        const auto from = at(card, QPointF(block(card)->boundingRect().right() - 11, 31));
        const auto to   = at(host, row < 0 ? QPointF(0, 31) : QPointF(0, 62 + row * 20));
        mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        settle();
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

    void run()
    {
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
