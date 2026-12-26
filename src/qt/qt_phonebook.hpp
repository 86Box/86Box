/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QT_PHONEBOOK_HPP
#define QT_PHONEBOOK_HPP

#include <QByteArray>
#include <QString>
#include <QVector>

/* The phone book file of a modem: a line for each number, then the address it
   calls. The modem ignores what follows on the line, which is the name here.
   Lines that it skips, and those that are not edited, are kept as they are. */
class PhoneBook {
public:
    struct Entry {
        QString number;
        QString address;
        QString name;
    };

    /**
     * @brief Read the file. One that does not exist is an empty phone book.
     *
     * @return False if it is there, but cannot be read.
     */
    bool load(const QString &path);
    /* What load() finds in the file now. */
    static bool read(const QString &path, QByteArray &data);

    /* The content of the file: as it was read, and with the changes. */
    const QByteArray &saved() const { return original; }
    QByteArray        data() const;

    QVector<Entry> entries() const;
    void           add(const Entry &entry);
    void           replace(int index, const Entry &entry);
    void           remove(int index);

    /* Whether the modem takes them. */
    static bool validNumber(const QString &number);
    static bool validAddress(const QString &address);

private:
    struct Line {
        QByteArray text; /* With its line ending. */
        bool       isEntry;
        Entry      entry;
    };
    static Line parse(const QByteArray &text);
    Line        line(const Entry &entry) const;
    int         lineOf(int index) const;

    QByteArray    original;
    QByteArray    ending = "\n";
    QVector<Line> lines;
};

#endif // QT_PHONEBOOK_HPP
