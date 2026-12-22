/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_recording_session.hpp"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QMenu>
#include <QMessageBox>
#include <QMainWindow>
#include <QStatusBar>
#include <QToolButton>
#include <QTimer>
#include <QPointer>
#include <QUrl>

namespace Recording {
namespace {
    struct Buttons {
        QAction *record, *pause, *finish;
        QMenu   *menu;
        explicit Buttons(QMenu *menu)
            : menu(menu)
        {
            record = menu->addAction(QIcon(":/settings/qt/icons/record.ico"), QCoreApplication::translate("MainWindow", "&Record"));
            pause  = menu->addAction(QIcon(":/menuicons/qt/icons/pause.ico"), QCoreApplication::translate("MainWindow", "&Pause"));
            finish = menu->addAction(QIcon(":/menuicons/qt/icons/stop.ico"), QCoreApplication::translate("MainWindow", "Stop"));
            for (auto *action : { record, pause, finish })
                action->setAutoRepeat(false);
            pause->setCheckable(true);
        }

        void state(bool canStart, bool busy, bool paused)
        {
            record->setEnabled(canStart);
            pause->setEnabled(busy);
            pause->setChecked(busy && paused);
            finish->setEnabled(busy);
        }
    };

    struct Controls : QObject {
        QWidget         *owner;
        Buttons          all;
        QTimer           timer;
        QToolButton     *indicator = nullptr;
        QAction         *divider;
        QVector<Group>   groups;
        QVector<Buttons> individual;

        explicit Controls(QWidget *window, QMenu *tools)
            : QObject(window)
            , owner(window)
            , all(tools->addMenu(QCoreApplication::translate("MainWindow", "Recording")))
        {
            auto *menu = all.menu;
            if (auto *main = qobject_cast<QMainWindow *>(owner)) {
                indicator = new QToolButton(main);
                indicator->setAutoRaise(true);
                indicator->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
                indicator->setPopupMode(QToolButton::InstantPopup);
                indicator->setMenu(menu);
                indicator->setToolTip(menu->title());
                main->statusBar()->addPermanentWidget(indicator);
                indicator->hide();
            }
            all.record->setObjectName("record_start");
            all.pause->setObjectName("record_pause");
            all.finish->setObjectName("record_stop");
            menu->insertSection(all.record, QCoreApplication::translate("SettingsInputRouting", "User controlled"));
            connectButtons(all, {});
            menu->addSeparator();
            divider    = menu->addSeparator();
            auto *open = menu->addAction(QCoreApplication::translate("MainWindow", "Open recordings folder"));
            connect(open, &QAction::triggered, this, [] {
                if (QDir().mkpath(Session::folder()))
                    QDesktopServices::openUrl(QUrl::fromLocalFile(Session::folder()));
            });
            connect(&timer, &QTimer::timeout, this, [this] {
                const auto errors = Session::reap();
                update();
                if (!errors.isEmpty())
                    warning(errors.join('\n'));
            });
            refresh();
            start({}, true);
        }

        void warning(const QString &message)
        {
            auto *box = new QMessageBox(QMessageBox::Warning, QCoreApplication::translate("MainWindow", "Recording"), message, QMessageBox::Ok, owner);
            box->setAttribute(Qt::WA_DeleteOnClose);
            box->setTextFormat(Qt::PlainText);
            box->open();
        }

        void refresh()
        {
            groups = Session::groups();
            for (const auto &buttons : individual) {
                all.menu->removeAction(buttons.menu->menuAction());
                buttons.menu->setObjectName({});
                buttons.menu->deleteLater();
            }
            individual.clear();
            for (const auto &g : groups) {
                auto *menu = new QMenu(g.title().replace("&", "&&"), all.menu);
                menu->setObjectName(g.key());
                all.menu->insertMenu(divider, menu);
                individual.append(Buttons(menu));
                connectButtons(individual.last(), g.key());
            }
            update();
        }

        void connectButtons(const Buttons &buttons, const QString &key)
        {
            connect(buttons.record, &QAction::triggered, this, [this, key] { start(key); });
            connect(buttons.pause, &QAction::triggered, this, [this, key](bool paused) { change(key, false, paused); });
            connect(buttons.finish, &QAction::triggered, this, [this, key] { change(key, true, false); });
        }

        void change(const QString &key, bool stop, bool paused)
        {
            Session::change(key, stop, paused);
            if (stop)
                refresh();
            else
                update();
        }

        void start(const QString &key, bool startup = false)
        {
            const auto error = Session::start(groups, key, startup);
            if (!error.isEmpty())
                warning(error);
            update();
        }

        void update()
        {
            bool        canStart = false, busy = false, paused = true;
            bool        any = false, allPaused = true;
            const auto  snapshot = Session::snapshot(groups);
            const auto &states   = snapshot.states;
            // QAction changes can invoke slots synchronously. Keep the capture
            // callbacks free to enqueue samples during UI updates.
            for (int i = 0; i < states.size(); ++i) {
                const auto &s       = states.at(i);
                auto       &buttons = individual[i];
                buttons.state(s.available, s.running, s.paused);
                buttons.menu->setIcon(!s.running ? QIcon() : s.paused ? all.pause->icon()
                                                                      : all.record->icon());
                if (groups.at(i).first().policy == Manual) {
                    canStart |= s.available;
                    busy |= s.running;
                    paused &= !s.running || s.paused;
                }
                any |= s.running;
                allPaused &= !s.running || s.paused;
            }
            all.state(canStart, busy, paused);
            if (indicator) {
                indicator->setIcon(allPaused && any ? all.pause->icon() : all.record->icon());
                indicator->setVisible(snapshot.pending);
                const auto seconds = snapshot.elapsed / 1000;
                indicator->setText(!any ? QStringLiteral("…") : QStringLiteral("%1:%2:%3").arg(seconds / 3600, 2, 10, QLatin1Char('0')).arg(seconds / 60 % 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0')));
            }
            if (!snapshot.pending)
                timer.stop();
            else if (!timer.isActive())
                timer.start(200);
        }
    };
    QPointer<Controls> controls;
}

QList<QAction *>
install(QWidget *owner, QMenu *tools)
{
    controls = new Controls(owner, tools);
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, owner, &shutdown);
    return { controls->all.record, controls->all.pause, controls->all.finish };
}

void
refresh()
{
    if (controls)
        controls->refresh();
}
}
