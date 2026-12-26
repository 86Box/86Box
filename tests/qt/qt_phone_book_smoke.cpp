/*
 * 86Box    Smoke test of the phone book under Routing > Network.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Linux LD_PRELOAD helper: see qt_phone_book_smoke.py. It uses the page in the
 * real Settings dialog, and closes that with OK or Cancel.
 */
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>

#include <cstdio>
#include <cstdlib>
#include <functional>

namespace {
[[noreturn]] void
fail(const QString &what)
{
    fprintf(stderr, "smoke: FAIL: %s\n", qPrintable(what));
    fflush(nullptr);
    _Exit(1);
}

struct Smoke {
    QDialog *dialog;

    void check(bool ok, const QString &what)
    {
        if (!ok)
            fail(what);
        fprintf(stderr, "smoke: ok: %s\n", qPrintable(what));
    }

    template <typename T> T *get(const char *name)
    {
        auto *widget = dialog->findChild<T *>(name);
        if (!widget)
            fail(QString("no ") + name);
        return widget;
    }

    QPushButton *button(const char *name) { return get<QPushButton>(name); }
    QString      file() { return get<QLineEdit>("phoneBookFile")->text(); }
    QString      note() { return get<QLabel>("phoneBookNote")->text(); }
    bool         warned() { return get<QLabel>("phoneBookWarning")->isVisible(); }

    /* 0000, which is no entry of the file: the first row, if it is there. */
    bool internet()
    {
        auto *first = get<QTreeWidget>("phoneBookList")->topLevelItem(0);
        return first && (first->text(0) == "0000") && !(first->flags() & Qt::ItemIsSelectable);
    }

    /* The entries, a row as "number|address|name". */
    QStringList rows()
    {
        QStringList all;
        auto       *list = get<QTreeWidget>("phoneBookList");
        for (int i = internet(); i < list->topLevelItemCount(); i++) {
            auto *item = list->topLevelItem(i);
            all.append(item->text(0) + '|' + item->text(1) + '|' + item->text(2));
        }
        return all;
    }

    void select(int row)
    {
        auto *list = get<QTreeWidget>("phoneBookList");
        list->setCurrentItem(list->topLevelItem(row + internet()));
    }

    void modem(const QString &port)
    {
        auto *box = get<QComboBox>("phoneBookModem");
        if (box->findText(port) < 0)
            fail("no modem on " + port);
        box->setCurrentIndex(box->findText(port));
    }

    void open()
    {
        button("expansionRouting")->click();
        QApplication::processEvents();
        auto *tabs = get<QTabWidget>("routingTypes");
        tabs->setCurrentIndex(tabs->count() - 1);
        QApplication::processEvents();
    }

    /* Click, and answer the window that this opens. */
    template <typename T> void answer(const std::function<void()> &click, const std::function<void(T *)> &reply)
    {
        bool   seen = false;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *window = qobject_cast<T *>(QApplication::activeModalWidget());
            if (!window || (window == dialog))
                return;
            timer.stop();
            seen = true;
            reply(window);
        });
        timer.start(10);
        click();
        check(seen, "a window opened");
    }

    /* Fill in an entry. Empty when it was taken, or the reason why not. */
    QString entry(const char *action, const QString &number, const QString &address, const QString &name)
    {
        QString problem;
        answer<QDialog>([&] { button(action)->click(); }, [&](QDialog *window) {
            window->findChild<QLineEdit *>("number")->setText(number);
            window->findChild<QLineEdit *>("address")->setText(address);
            window->findChild<QLineEdit *>("name")->setText(name);
            auto *ok = window->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
            if (ok->isEnabled()) {
                ok->click();
                return;
            }
            problem = "refused";
            for (auto *label : window->findChildren<QLabel *>())
                if (label->text().endsWith('.'))
                    problem = label->text();
            window->reject();
        });
        return problem;
    }

    void pick(const char *action, const QString &path)
    {
        answer<QFileDialog>([&] { button(action)->click(); }, [&](QFileDialog *window) {
            window->findChild<QLineEdit *>("fileNameEdit")->setText(path);
            QMetaObject::invokeMethod(window, "accept");
        });
    }

    void run()
    {
        const auto scenario = qEnvironmentVariable("SMOKE_SCENARIO");
        const auto folder   = qEnvironmentVariable("SMOKE_VM") + '/';

        open();
        if (scenario == "none") {
            check(!get<QComboBox>("phoneBookModem")->isEnabled() && !button("phoneBookAdd")->isEnabled() &&
                  !button("phoneBookChange")->isEnabled() && !button("phoneBookCopy")->isEnabled() &&
                  get<QTreeWidget>("phoneBookList")->isVisible() && !note().isEmpty() && !warned(), "without a modem it is there, in grey");
        } else if (scenario == "added" || scenario == "added and used") {
            auto *port = get<QComboBox>("comboBoxCom2");
            port->setCurrentIndex(port->findText("Standard Hayes-compliant Modem", Qt::MatchContains));
            open();
            modem("COM2");
            check(internet() && rows().isEmpty() && button("phoneBookAdd")->isEnabled() && (file() == "phonebook_com2_2.txt"),
                  "a modem put in on the Ports page has an empty phone book, with 0000");
            if (scenario == "added and used")
                check(entry("phoneBookAdd", "5551234", "bbs.example.com", "").isEmpty(), "a number is added");
            port->setCurrentIndex(0);
            open();
            check(!get<QComboBox>("phoneBookModem")->isEnabled() && !internet(), "without the modem it is grey again");
            port->setCurrentIndex(port->findText("Standard Hayes-compliant Modem", Qt::MatchContains));
            open();
            check(rows().size() == (scenario == "added and used"), "and as it was when the modem is back");
        } else if (scenario == "missing") {
            modem("COM2");
            check((file() == "gone.txt") && internet() && rows().isEmpty(), "a file that is gone is an empty phone book");
            check(entry("phoneBookAdd", "5551234", "bbs.example.com", "").isEmpty(), "a number is added");
        } else if (scenario == "untouched") {
            modem("COM1");
            check(rows().isEmpty() && (file() == "phonebook_com1.txt") && note().isEmpty(), "COM1 has none yet");
            modem("COM2");
            check((file() == "mine.txt") && (rows().size() == 3), "and COM2 has");
        } else if (scenario == "new") {
            modem("COM2");
            check(rows().isEmpty() && (file() == "phonebook_com2_2.txt"), "a new file does not take the name of another");
            check(internet(), "0000 is listed, and cannot be selected");
            check(!entry("phoneBookAdd", "0000", "bbs.example.com", "").isEmpty(), "or added");
            check(!button("phoneBookEdit")->isEnabled() && !button("phoneBookRemove")->isEnabled(), "nothing to edit yet");
            check(!entry("phoneBookAdd", "555 1234", "bbs.example.com:23", "").isEmpty(), "a number with a space is refused");
            check(!entry("phoneBookAdd", "5551234", "bbs example", "").isEmpty(), "an address with a space is refused");
            check(!entry("phoneBookAdd", "5551234", "", "").isEmpty(), "a number without an address is refused");
            check(entry("phoneBookAdd", "5551234", "bbs.example.com:23", "Kedvenc BBS, őű").isEmpty(), "a number is added");
            check(!entry("phoneBookAdd", "5551234", "other.example.com", "").isEmpty(), "the same number again is refused");
            check(!QFile::exists(folder + file()), "no file before OK");
        } else if (scenario == "edit" || scenario == "cancel" || scenario == "outside") {
            modem("COM2");
            check(file() == "mine.txt", "the file of the modem");
            check(rows() == QStringList({ "111|one.example.com:23|First one", "222|two.example.com|", "333|three.example.com:2323|Third" }),
                  "what the modem would read, and nothing else");
            select(1);
            check(entry("phoneBookEdit", "222", "two.example.com:99", "Second").isEmpty(), "a line is edited");
            select(0);
            button("phoneBookRemove")->click();
            check(rows() == QStringList({ "222|two.example.com:99|Second", "333|three.example.com:2323|Third" }), "a line is removed");
            check(entry("phoneBookAdd", "444", "four.example.com", "").isEmpty(), "a line is added");
            if (scenario == "outside") {
                QFile other(folder + "mine.txt");
                if (!other.open(QIODevice::Append) || other.write("999 nine.example.com\n") < 0)
                    fail("cannot write mine.txt");
                other.close();
                answer<QMessageBox>([&] { dialog->accept(); }, [](QMessageBox *box) { box->button(QMessageBox::No)->click(); });
                check(dialog->isVisible(), "a file changed by another program is not overwritten without asking");
            }
        } else if (scenario == "shared") {
            modem("COM1");
            check(note().contains("COM2") && warned() && (rows().size() == 3), "it tells that COM2 has the same file");
            check(entry("phoneBookAdd", "444", "four.example.com", "").isEmpty(), "a number is added on COM1");
            modem("COM2");
            check(note().contains("COM1") && (rows().size() == 4), "and it is there on COM2");
            pick("phoneBookCopy", folder + "own.txt");
            check((file() == "own.txt") && note().isEmpty() && !warned() && (rows().size() == 4), "COM2 has a copy of its own");
            select(0);
            button("phoneBookRemove")->click();
            modem("COM1");
            check((file() == "mine.txt") && note().isEmpty() && (rows().size() == 4), "which COM1 does not follow");
        } else if (scenario == "change") {
            modem("COM2");
            pick("phoneBookChange", folder + "phonebook_com2.txt");
            check((file() == "phonebook_com2.txt") && (rows() == QStringList("0000|seven.example.com|")) && !internet(),
                  "another file, with an entry of its own for 0000");
        }

        if (qEnvironmentVariableIsSet("SMOKE_SHOT"))
            get<QTabWidget>("routingTypes")->window()->grab().save(qEnvironmentVariable("SMOKE_SHOT"));
        fprintf(stderr, "smoke: PASS\n");
        if (scenario == "cancel" || scenario == "outside")
            dialog->reject();
        else
            dialog->accept();
    }
};

void
start()
{
    auto *timer = new QTimer(qApp);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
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
