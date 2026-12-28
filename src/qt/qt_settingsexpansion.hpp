/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef QT_SETTINGSEXPANSION_HPP
#define QT_SETTINGSEXPANSION_HPP

#include "qt_expansion_layout.hpp"
#include "qt_expansion_controls.hpp"

#include <QWidget>

class QLabel;
class QListWidget;
class QPushButton;
class QGroupBox;
class QTabBar;
class Settings;
class ExpansionPreview;
class ExpansionTreeBinding;
struct _device_;
namespace Expansion {
struct CardChoice;
namespace Memory {
struct Population;
}
}

class SettingsExpansion : public QWidget {
    Q_OBJECT
    // The device tree layout reads this page; see qt_expansion_treebinding.hpp.
    friend class ExpansionTreeBinding;

public:
    explicit SettingsExpansion(Settings *parent);
    static void openLive(QWidget *parent);
    int changed() const;
    void save();
    void refresh();
    bool validateSlots();
    bool commitBatteryReset();
    bool selectManagerDevice(const QString &target, const QByteArray &control);
    bool voodooSli() const { return sli; }
    void setVoodooSli(bool enabled) { sli = enabled; }

public slots:
    void onCurrentMachineChanged(int id);

private:
    struct Assignment {
        QByteArray control;
        QString card;
        bool sliPartner = false;
    };

    void loadLayout();
    void ensureCardPages();
    bool cardChoices(int boardIndex, int row, Expansion::TreeCategory filter,
                     QVector<Expansion::CardChoice> *output = nullptr) const;
    void chooseCard(int row, Expansion::TreeCategory category = Expansion::TreeCategory::Uncategorized);
    bool removePrimaryVideo();
    void removeSlot(int row);
    void showSlotContextMenu(int row, const QPoint &globalPos, const QList<QAction *> &first = {});
    void toggleBattery();
    bool canMoveSlot(int fromRow, int toRow) const;
    void moveSlotCard(int fromRow, int toRow);
    void editRow(int row);
    void editSystem(bool memory);
    bool accepts5161(int row) const;
    void sync5161();
    void rebuildBoards(int preferred = 0);
    void showBoard(int index);
    void syncDevices();
    bool addOverflowBridge();
    QString sliLink(const QString &slot) const;
    QPushButton *configuration(int row) const;
    const Expansion::Layout &board() const;
    int currentRow() const;
    Expansion::Memory::Population memoryPopulation() const;
    int hostSlot() const;
    bool fixedBridgeActive() const;
    QString boardName() const;
    QString upstreamDescription() const;
    void applyLayout(const QString &path, const Expansion::Layout &parsed, bool fromConfig);
    void selectRow(int row);
    QString assignedName(const QString &slot, Expansion::Physical *physical = nullptr,
                         const _device_ **device = nullptr) const;
    int occupiedBay(const Expansion::Slot &slot) const;
    QByteArray section() const;

    Settings *settings;
    QGroupBox *boardGroup;
    QLabel *noteTitle;
    QLabel *noteValue;
    QLabel *noteIcon;
    QStringList unplaced;
    bool sli;
    bool missingSliSlot = false;
    bool pciOverflow = false;
    bool opening = false;
    bool nvrResetPending = false;
    ExpansionPreview *preview;
    QLabel *status;
    QLabel *summary;
    QLabel *description;
    QTabBar *tabs;
    QPushButton *configure;
    QPushButton *routing;
    QPushButton *removeCard;
    QPushButton *openBoard;
    QLabel *installedHeading;
    QListWidget *installedList;
    QWidget *systemActions;
    QVector<Expansion::Layout> children;
    QStringList hosts; // Empty ID for a machine-supplied board.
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
    ExpansionTreeBinding *treeBinding = nullptr;
};

#endif
