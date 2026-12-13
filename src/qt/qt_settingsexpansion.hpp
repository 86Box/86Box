/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef QT_SETTINGSEXPANSION_HPP
#define QT_SETTINGSEXPANSION_HPP

#include "qt_expansion_layout.hpp"

#include <QWidget>

class QLabel;
class QPushButton;
class BoardStage;
class QTabBar;
class QToolButton;
class Settings;
class ExpansionPreview;

class SettingsExpansion : public QWidget {
    Q_OBJECT

public:
    explicit SettingsExpansion(Settings *parent);
    int changed() const;
    void save();
    void refresh();

public slots:
    void onCurrentMachineChanged(int id);

private:
    struct Assignment {
        QByteArray control;
        QString card;
    };

    void loadLayout();
    void ensureCardPages();
    void chooseCard(int row);
    void editRow(int row);
    void editSystem(bool memory);
    void rebuildBoards(int preferred = 0);
    void showBoard(int index);
    void syncDevices();
    QPushButton *configuration(int row) const;
    const Expansion::Layout &board() const;
    int currentRow() const;
    int hostSlot() const;
    void applyLayout(const QString &path, const Expansion::Layout &parsed, bool fromConfig);
    void selectRow(int row);
    QString assignedName(const QString &slot) const;
    QByteArray section() const;

    Settings *settings;
    BoardStage *stage;
    QLabel *noteTitle;
    QLabel *noteValue;
    QLabel *noteIcon;
    QStringList unplaced;
    ExpansionPreview *preview;
    QLabel *status;
    QLabel *summary;
    QLabel *description;
    QTabBar *tabs;
    QPushButton *configure;
    QPushButton *openBoard;
    QVector<Expansion::Layout> children;
    QStringList hosts;
    bool schematic = false;
    QString layoutError;
    int active = 0;
    QPushButton *assign;
    QString machine;
    QString layoutPath;
    QString savedPath;
    Expansion::Layout layout;
    QHash<QString, Assignment> assignments;
    QHash<QString, Assignment> savedAssignments;
};

#endif
