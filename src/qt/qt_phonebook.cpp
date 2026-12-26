/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The phone book file of a modem, as modem_read_phonebook_file() reads it. */
#include "qt_phonebook.hpp"
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <cstring>

extern "C" {
#include <86box/86box.h>
#include <86box/modem/modem_common.h>
}

bool
PhoneBook::validNumber(const QString &number)
{
    return !number.isEmpty() && (number.size() < MODEM_NUMBER_BUFFER_SIZE) &&
           std::all_of(number.cbegin(), number.cend(), [](QChar c) {
               return (c.unicode() < 128) && c.unicode() && strchr("0123456789*=,;#+>", c.toLatin1());
           });
}

bool
PhoneBook::validAddress(const QString &address)
{
    return !address.isEmpty() && (address.toUtf8().size() < MODEM_NUMBER_BUFFER_SIZE) &&
           std::none_of(address.cbegin(), address.cend(), [](QChar c) { return c.isSpace(); });
}

PhoneBook::Line
PhoneBook::parse(const QByteArray &text)
{
    const auto blank = [](char c) { return (c == ' ') || (c == '\t'); };
    /* Up to the first blank, and the rest. */
    const auto take = [blank](QByteArray &rest) {
        const auto end  = std::find_if(rest.cbegin(), rest.cend(), blank) - rest.cbegin();
        const auto word = rest.left(end);
        rest            = rest.mid(end).trimmed();
        return QString::fromUtf8(word);
    };

    const auto  end  = std::find_if(text.cbegin(), text.cend(), [](char c) { return (c == '\r') || (c == '\n'); });
    QByteArray  rest = text.left(end - text.cbegin()).trimmed();
    Line        line { text, false, {} };
    line.entry.number  = take(rest);
    line.entry.address = take(rest);
    line.entry.name    = QString::fromUtf8(rest);
    line.isEntry       = validNumber(line.entry.number) && !line.entry.address.isEmpty();
    return line;
}

bool
PhoneBook::read(const QString &path, QByteArray &data)
{
    QFile file(path);

    data.clear();
    if (!QFileInfo::exists(path))
        return true;
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
        return false;
    data = file.readAll();
    return file.error() == QFileDevice::NoError;
}

bool
PhoneBook::load(const QString &path)
{
    lines.clear();
    if (!read(path, original))
        return false;
    for (int start = 0; start < original.size();) {
        const int newline = int(original.indexOf('\n', start));
        const int next    = newline < 0 ? int(original.size()) : newline + 1;
        lines.append(parse(original.mid(start, next - start)));
        start = next;
    }
    if (original.contains("\r\n"))
        ending = "\r\n";
    return true;
}

QByteArray
PhoneBook::data() const
{
    QByteArray all;

    for (const auto &line : lines)
        all += line.text;
    return all;
}

QVector<PhoneBook::Entry>
PhoneBook::entries() const
{
    QVector<Entry> all;

    for (const auto &line : lines)
        if (line.isEntry)
            all.append(line.entry);
    return all;
}

int
PhoneBook::lineOf(int index) const
{
    for (int i = 0; i < lines.size(); i++)
        if (lines[i].isEntry && !index--)
            return i;
    return -1;
}

PhoneBook::Line
PhoneBook::line(const Entry &entry) const
{
    QString text = entry.number + ' ' + entry.address;

    if (const auto name = entry.name.simplified(); !name.isEmpty())
        text += ' ' + name;
    return parse(text.toUtf8() + ending);
}

void
PhoneBook::add(const Entry &entry)
{
    if (!lines.isEmpty() && !lines.last().text.endsWith('\n'))
        lines.last().text += ending;
    lines.append(line(entry));
}

void
PhoneBook::replace(int index, const Entry &entry)
{
    if (const int i = lineOf(index); i >= 0)
        lines[i] = line(entry);
}

void
PhoneBook::remove(int index)
{
    if (const int i = lineOf(index); i >= 0)
        lines.remove(i);
}
