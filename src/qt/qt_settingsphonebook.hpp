/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QT_SETTINGSPHONEBOOK_HPP
#define QT_SETTINGSPHONEBOOK_HPP

#include "qt_phonebook.hpp"
#include <QMap>
#include <QWidget>
#include <map>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class SettingsPorts;

/* The phone books of the modems on the COM ports, under Routing > Network.
   A phone book belongs to its file, so two modems with the same file share it.
   Nothing is written, neither a file nor the configuration, before OK. */
class SettingsPhoneBook : public QWidget {
    Q_OBJECT

public:
    explicit SettingsPhoneBook(QWidget *parent = nullptr);

    void setPorts(SettingsPorts *ports);
    /* Show the modems and files as they are now. */
    void refresh();

    /* Tells the Ports page which modems have to read their phone book again, so ask this first. */
    int changed();
    /**
     * @brief Write the changed files.
     *
     * @return False if one was not written, and the dialog has to stay open.
     */
    bool write();
    /* Set the file of each modem in the configuration. */
    void save();

private:
    struct Book {
        PhoneBook content;
        QString   path;
        bool      readable = true;
        bool      copy     = false; /* Made with Save a copy: written even if it is empty. */

        bool changed() const { return copy || (content.data() != content.saved()); }
    };
    struct Choice {
        QString path;
        QString configured; /* The setting it replaces. Once that changes, the choice is over. */
    };

    static QString configured(int port);
    static QString key(const QString &path);
    QString        freePath(int port) const;
    QString        path(int port);
    Book          &book(int port);
    /* The file to have in the configuration. */
    QString        wanted(int port);
    int            port() const;
    /* The selected entry of the phone book, or -1. */
    int            selectedEntry() const;

    void selectEntry(int index);
    void edit(bool existing);
    void remove();
    void chooseFile();
    void saveCopy();
    void updateButtons();

    SettingsPorts *ports = nullptr;
    std::map<QString, Book> books; /* By key(). A Book stays where it is when another is added. */
    QMap<int, Choice>       choices;
    QMap<int, QString>      defaults;

    QComboBox   *modem;
    QTreeWidget *list;
    QPushButton *addButton;
    QPushButton *editButton;
    QPushButton *removeButton;
    QLineEdit   *file;
    QPushButton *changeButton;
    QPushButton *copyButton;
    QLabel      *warning;
    QLabel      *note;
};

#endif // QT_SETTINGSPHONEBOOK_HPP
