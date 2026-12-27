/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The phone books of the modems, under Routing > Network. */
#include "qt_settingsphonebook.hpp"
#include "qt_defs.hpp"
#include "qt_preferences.hpp"
#include "qt_settings_completer.hpp"
#include "qt_settingsports.hpp"
#include "qt_util.hpp"
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStyle>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>

extern "C" {
#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/char.h>
#include <86box/modem/modem_common.h>
}

namespace {
constexpr const char *Setting = "phonebook_file";
/* Dialled without an entry of its own, modem_dial() connects this to SLiRP. */
constexpr const char *InternetNumber = "0000";

bool
hasInternetNumber(const QVector<PhoneBook::Entry> &entries)
{
    return std::any_of(entries.cbegin(), entries.cend(), [](const auto &entry) { return entry.number == InternetNumber; });
}

QString
fileFilter()
{
    return SettingsPhoneBook::tr("Text files") + util::DlgFilter({ "txt" }) +
           SettingsPhoneBook::tr("All files") + util::DlgFilter({ "*" }, true);
}

/* Where the modem finds a file, as plat_fopen() does. */
QString
resolved(const QString &path)
{
#ifdef Q_OS_WINDOWS
    return QFileInfo(path).absoluteFilePath();
#else
    return QDir(QString::fromUtf8(usr_path)).absoluteFilePath(path);
#endif
}

/* Ask for an entry. The modem takes the first of two equal numbers, so there cannot be another. */
bool
editEntry(QWidget *parent, const QString &title, PhoneBook::Entry &entry, const QStringList &others)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setObjectName("phoneBookEntry");
    auto *layout  = new QVBoxLayout(&dialog);
    auto *form    = new QFormLayout;
    auto *number  = new QLineEdit(entry.number, &dialog);
    auto *address = new QLineEdit(entry.address, &dialog);
    auto *name    = new QLineEdit(entry.name, &dialog);
    auto *error   = new QLabel(&dialog);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);

    number->setObjectName("number");
    address->setObjectName("address");
    name->setObjectName("name");
    number->setPlaceholderText(SettingsPhoneBook::tr("5551234"));
    address->setPlaceholderText(SettingsPhoneBook::tr("bbs.example.com:23"));
    address->setMinimumWidth(280);
    form->addRow(SettingsPhoneBook::tr("Number"), number);
    form->addRow(SettingsPhoneBook::tr("Address"), address);
    form->addRow(SettingsPhoneBook::tr("Name"), name);
    layout->addLayout(form);
    layout->addWidget(error);
    layout->addWidget(buttons);

    const auto check = [&] {
        const auto text = number->text().trimmed(), target = address->text().trimmed();
        const auto what = (!text.isEmpty() && !PhoneBook::validNumber(text)) ?
                              SettingsPhoneBook::tr("A number can have digits and * = , ; # + > in it, without spaces.") :
                          others.contains(text) ? SettingsPhoneBook::tr("This number is already in the list.") :
                          (!target.isEmpty() && !PhoneBook::validAddress(target)) ?
                              SettingsPhoneBook::tr("An address cannot have spaces in it.") : QString();
        error->setText(what);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(what.isEmpty() && !text.isEmpty() && !target.isEmpty());
    };
    QObject::connect(number, &QLineEdit::textChanged, &dialog, check);
    QObject::connect(address, &QLineEdit::textChanged, &dialog, check);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    check();

    if (dialog.exec() != QDialog::Accepted)
        return false;
    entry = { number->text().trimmed(), address->text().trimmed(), name->text().simplified() };
    return true;
}
}

SettingsPhoneBook::SettingsPhoneBook(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    const auto button = [this](const QString &text, const char *name) {
        auto *b = new QPushButton(text, this);
        b->setObjectName(name);
        b->setAutoDefault(false);
        return b;
    };

    auto *top = new QHBoxLayout;
    layout->addLayout(top);
    modem = new QComboBox(this);
    modem->setObjectName("phoneBookModem");
    modem->setMinimumWidth(120);
    auto *modemLabel = new QLabel(tr("&Modem:"), this);
    modemLabel->setBuddy(modem);
    top->addWidget(modemLabel);
    top->addWidget(modem);
    top->addStretch();
    addButton    = button(tr("&Add…"), "phoneBookAdd");
    editButton   = button(tr("&Edit…"), "phoneBookEdit");
    removeButton = button(tr("&Remove"), "phoneBookRemove");
    for (auto *b : { addButton, editButton, removeButton })
        top->addWidget(b);

    list = new QTreeWidget(this);
    list->setObjectName("phoneBookList");
    list->setAccessibleName(tr("Phone book"));
    list->setHeaderLabels({ tr("Number"), tr("Address"), tr("Name") });
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->setMinimumHeight(70);
    list->header()->resizeSection(0, 140);
    list->header()->resizeSection(1, 260);
    layout->addWidget(list, 1);

    auto *bottom = new QGridLayout;
    layout->addLayout(bottom);
    file = new QLineEdit(this);
    file->setObjectName("phoneBookFile");
    file->setReadOnly(true);
    file->setAccessibleName(tr("Phonebook File"));
    changeButton = button(tr("&Change…"), "phoneBookChange");
    copyButton   = button(tr("&Save a copy…"), "phoneBookCopy");
    bottom->addWidget(new QLabel(tr("File:"), this), 0, 0);
    bottom->addWidget(file, 0, 1);
    bottom->addWidget(changeButton, 0, 2);
    bottom->addWidget(copyButton, 0, 3);
    bottom->setColumnStretch(1, 1);
    /* About the file, so under its name. */
    auto *line = new QHBoxLayout;
    bottom->addLayout(line, 1, 1, 1, 3);
    warning = new QLabel(this);
    warning->setObjectName("phoneBookWarning");
    const int size = style()->pixelMetric(QStyle::PM_SmallIconSize);
    warning->setPixmap(QIcon(QStringLiteral(":/misc/qt/icons/warning.ico")).pixmap(size, size));
    note = new QLabel(this);
    note->setObjectName("phoneBookNote");
    line->addWidget(warning);
    line->addWidget(note, 1);

    connect(modem, qOverload<int>(&QComboBox::currentIndexChanged), this, &SettingsPhoneBook::refresh);
    connect(list, &QTreeWidget::itemSelectionChanged, this, &SettingsPhoneBook::updateButtons);
    connect(list, &QTreeWidget::itemDoubleClicked, this, [this] { edit(true); });
    connect(addButton, &QPushButton::clicked, this, [this] { edit(false); });
    connect(editButton, &QPushButton::clicked, this, [this] { edit(true); });
    connect(removeButton, &QPushButton::clicked, this, &SettingsPhoneBook::remove);
    connect(changeButton, &QPushButton::clicked, this, &SettingsPhoneBook::chooseFile);
    connect(copyButton, &QPushButton::clicked, this, &SettingsPhoneBook::saveCopy);
    auto *del = new QShortcut(QKeySequence::Delete, list);
    del->setContext(Qt::WidgetShortcut);
    connect(del, &QShortcut::activated, this, &SettingsPhoneBook::remove);
}

void
SettingsPhoneBook::setPorts(SettingsPorts *page)
{
    if (ports != page) {
        ports = page;
        connect(ports, &SettingsPorts::modemConfigured, this, &SettingsPhoneBook::refresh);
    }
    refresh();
}

QString
SettingsPhoneBook::configured(int port)
{
    device_context_t context;

    device_set_context(&context, &char_modem_device, port + 1);
    return QString::fromUtf8(config_get_string(context.name, Setting, nullptr));
}

/* The same for every way to write the path of a file, whether it is there yet or not. */
QString
SettingsPhoneBook::key(const QString &path)
{
    const QFileInfo file(path);

    return file.exists() ? file.canonicalFilePath() : QDir(QDir(file.absolutePath()).canonicalPath()).filePath(file.fileName());
}

/* A name in the folder of the machine that no file has. */
QString
SettingsPhoneBook::freePath(int port) const
{
    const QDir folder(QString::fromUtf8(usr_path));

    for (int i = 1;; i++) {
        const auto name = QStringLiteral("phonebook_com%1%2.txt").arg(port + 1).arg(i > 1 ? QStringLiteral("_%1").arg(i) : QString());
        const auto path = folder.absoluteFilePath(name);
        if (!books.count(key(path)) && !QFileInfo::exists(path))
            return path;
    }
}

QString
SettingsPhoneBook::path(int port)
{
    const auto setting = configured(port);

    if (const auto choice = choices.constFind(port); (choice != choices.cend()) && (choice->configured == setting))
        return choice->path;
    if (!setting.isEmpty())
        return resolved(setting);
    if (!defaults.contains(port))
        defaults.insert(port, freePath(port));
    return defaults.value(port);
}

SettingsPhoneBook::Book &
SettingsPhoneBook::book(int port)
{
    const auto file = path(port);
    const auto id   = key(file);

    if (!books.count(id)) {
        Book loaded;
        loaded.path     = file;
        loaded.readable = loaded.content.load(file);
        books.emplace(id, loaded);
    }
    return books.at(id);
}

QString
SettingsPhoneBook::wanted(int port)
{
    const auto setting = configured(port);
    const auto file    = path(port);

    /* The file the setting already has, or the one it would get, with nothing to save in it yet. */
    const bool same = setting.isEmpty() ? ((file == defaults.value(port)) && !book(port).changed()) : (file == resolved(setting));
    return same ? setting : file;
}

int
SettingsPhoneBook::port() const
{
    return modem->currentIndex() < 0 ? -1 : modem->currentData().toInt();
}

void
SettingsPhoneBook::refresh()
{
    if (!ports)
        return;

    const auto modems = ports->modemPorts();
    {
        const QSignalBlocker blocker(modem);
        const int            current = port();
        modem->clear();
        for (int i : modems)
            modem->addItem(tr("COM%1").arg(i + 1), i);
        modem->setCurrentIndex(modems.isEmpty() ? -1 : qMax(0, int(modems.indexOf(current))));
        modem->setEnabled(!modems.isEmpty());
    }

    const int current = port();
    const int row     = selectedEntry();
    list->clear();
    file->clear();
    file->setToolTip({});
    note->clear();
    if (current < 0) {
        note->setText(tr("There is no modem on a COM port."));
    } else {
        const auto &shown  = book(current);
        const auto  folder = QDir(QString::fromUtf8(usr_path)).absolutePath() + '/';
        const auto  entries = shown.content.entries();
        if (!hasInternetNumber(entries)) {
            auto *internet = new QTreeWidgetItem(list, { InternetNumber, tr("SLiRP"), tr("Internet (built in)") });
            internet->setFlags(Qt::NoItemFlags);
            internet->setData(0, Qt::UserRole, -1);
        }
        for (int i = 0; i < entries.size(); i++) {
            auto *item = new QTreeWidgetItem(list, { entries[i].number, entries[i].address, entries[i].name });
            item->setData(0, Qt::UserRole, i);
        }
        selectEntry(row);
        file->setText(shown.path.startsWith(folder) ? shown.path.mid(folder.size()) : QDir::toNativeSeparators(shown.path));
        file->setToolTip(QDir::toNativeSeparators(shown.path));
        file->setCursorPosition(0);

        QStringList others;
        for (int i : modems)
            if ((i != current) && (&book(i) == &book(current)))
                others.append(tr("COM%1").arg(i + 1));
        if (!book(current).readable)
            note->setText(tr("This file cannot be read."));
        else if (!others.isEmpty()) {
            const auto code = Preferences::languageIdToCode(lang_id);
            const auto locale = code == "system" ? QLocale::system() : QLocale(code);
            //: %1 lists the COM ports of the other modems sharing this phone book.
            note->setText(tr("Also used by %n other modem(s) on %1", nullptr, others.size())
                              .arg(locale.createSeparatedList(others)));
        }
    }
    /* Without a modem it is only told why the page is grey. */
    warning->setVisible((current >= 0) && !note->text().isEmpty());
    note->setVisible(!note->text().isEmpty());
    updateButtons();
}

int
SettingsPhoneBook::selectedEntry() const
{
    const auto items = list->selectedItems();

    return items.isEmpty() ? -1 : items.first()->data(0, Qt::UserRole).toInt();
}

/* This one, or the last if there are not so many. */
void
SettingsPhoneBook::selectEntry(int index)
{
    for (int i = list->topLevelItemCount() - 1; (index >= 0) && (i >= 0); i--) {
        const int entry = list->topLevelItem(i)->data(0, Qt::UserRole).toInt();
        if ((entry >= 0) && (entry <= index)) {
            list->setCurrentItem(list->topLevelItem(i));
            return;
        }
    }
}

void
SettingsPhoneBook::updateButtons()
{
    const int  current  = port();
    const bool editable = (current >= 0) && book(current).readable;
    const bool selected = editable && (selectedEntry() >= 0);

    list->setEnabled(editable);
    addButton->setEnabled(editable && (book(current).content.entries().size() < MODEM_PHONEBOOK_SIZE));
    editButton->setEnabled(selected);
    removeButton->setEnabled(selected);
    file->setEnabled(current >= 0);
    changeButton->setEnabled(current >= 0);
    copyButton->setEnabled(editable);
}

void
SettingsPhoneBook::edit(bool existing)
{
    const int index = selectedEntry();

    if ((port() < 0) || (existing && (index < 0)))
        return;

    auto            &content = book(port()).content;
    const auto       entries = content.entries();
    PhoneBook::Entry entry   = existing ? entries.value(index) : PhoneBook::Entry {};
    QStringList      others;
    for (int i = 0; i < entries.size(); i++)
        if (!existing || (i != index))
            others.append(entries[i].number);
    if (!hasInternetNumber(entries))
        others.append(InternetNumber);
    if (!editEntry(this, existing ? tr("Edit phone number") : tr("Add phone number"), entry, others))
        return;
    if (existing)
        content.replace(index, entry);
    else
        content.add(entry);
    refresh();
    selectEntry(existing ? index : int(entries.size()));
}

void
SettingsPhoneBook::remove()
{
    const int index = selectedEntry();

    if ((port() < 0) || (index < 0))
        return;
    book(port()).content.remove(index);
    refresh();
}

void
SettingsPhoneBook::chooseFile()
{
    const auto chosen = QFileDialog::getOpenFileName(this, QString(), QFileInfo(path(port())).path(), fileFilter());

    if (chosen.isEmpty())
        return;
    choices.insert(port(), { chosen, configured(port()) });
    refresh();
}

/* From here on, this modem uses the copy. Another one with the old file keeps that. */
void
SettingsPhoneBook::saveCopy()
{
    const auto chosen = QFileDialog::getSaveFileName(this, QString(), freePath(port()), fileFilter());

    if (chosen.isEmpty() || (key(chosen) == key(path(port()))))
        return;
    Book copy = book(port());
    copy.path = chosen;
    copy.copy = true;
    books.insert_or_assign(key(chosen), copy);
    choices.insert(port(), { chosen, configured(port()) });
    refresh();
}

int
SettingsPhoneBook::changed()
{
    bool any = std::any_of(books.cbegin(), books.cend(), [](const auto &item) { return item.second.changed(); });

    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        const bool file = wanted(i) != configured(i);
        any |= file;
        if ((file || book(i).changed()) && ports->modemPorts().contains(i))
            ports->modemChanged(i);
    }
    return any ? SETTINGS_CHANGED : 0;
}

bool
SettingsPhoneBook::write()
{
    for (const auto &item : books) {
        const auto &book = item.second;
        if (!book.changed())
            continue;

        const auto name = QDir::toNativeSeparators(book.path);
        QByteArray now;
        if (!book.copy && (!PhoneBook::read(book.path, now) || (now != book.content.saved())) &&
            (QMessageBox::question(this, tr("Phone book"),
                                   tr("%1 was changed by another program in the meantime. Do you want to overwrite it?").arg(name),
                                   QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes))
            return false;

        const auto data = book.content.data();
        QSaveFile  out(book.path);
        out.setDirectWriteFallback(true);
        if (!out.open(QIODevice::WriteOnly) || (out.write(data) != data.size()) || !out.commit()) {
            QMessageBox::critical(this, tr("Unable to write file"), tr("%1\n%2").arg(name, out.errorString()));
            return false;
        }
    }
    return true;
}

void
SettingsPhoneBook::save()
{
    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        const auto file = wanted(i);
        if (file == configured(i))
            continue;
        device_context_t context;
        device_set_context(&context, &char_modem_device, i + 1);
        config_set_string(context.name, Setting, file.toUtf8().constData());
    }
}
