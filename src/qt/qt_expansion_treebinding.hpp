/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Binds the device tree to the Expansion settings page.
 *
 *          This is the only file that reads the internals of
 *          SettingsExpansion. It uses no more than this:
 *
 *          - the members layout, children, hosts, active and the control
 *            of each assignment;
 *          - assignedName(), currentRow(), selectRow(), editRow() and
 *            showSlotContextMenu();
 *          - the members machine and the layout's components, and
 *            Expansion::Memory::populate() for the memory sockets;
 *          - the row numbers: 0 processor, 1 memory, 2 and up the slots of
 *            the shown board, then its components;
 *          - the object names expansionCanvas, a scroll area inside a
 *            group box with a vertical layout, expansionBoards, and
 *            expansionMachine, the button that opens the Machine page;
 *          - three calls from SettingsExpansion: the constructor creates
 *            the binding, refresh() calls refresh(), selectRow() calls
 *            selected();
 *          - from the Machine page: comboBoxMachine, comboBoxCPU,
 *            comboBoxSpeed, spinBoxRAM and currentRamKiB();
 *          - Settings::currentMachine() and machine_chipset_description()
 *            of machine_table.c.
 *
 *          The ports and drives come from the pages that edit them, which
 *          the device tree layout builds on opening, and open there:
 *
 *          - from the Ports page: checkBoxSerial1-4, comboBoxCom1-4,
 *            checkBoxParallel1-4, comboBoxLpt1-4, comboBoxUsbCard,
 *            comboBoxUsbHub, comboBoxUsbMsd and the tab tabUsb;
 *          - from the Input page: comboBoxKeyboard, comboBoxMouse,
 *            comboBoxTablet and comboBoxJoystick0;
 *          - from the Storage controllers page: checkBoxCassette;
 *          - from the PCMCIA tab, tabPcmcia: comboBoxPcmciaController,
 *            and Settings::currentPcmciaCard();
 *          - the DriveTreeView of each drive page, by its object name,
 *            and Harddrives::ControllerGroups for the controller that
 *            owns each drive;
 *          - Settings::showManagerProperty() to edit them.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#ifndef QT_EXPANSION_TREEBINDING_HPP
#define QT_EXPANSION_TREEBINDING_HPP

#include <QHash>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QVector>

#include "qt_expansion_tree.hpp"

class SettingsExpansion;
class SettingsMachine;
struct _device_;
class QGroupBox;
class QPushButton;
class QTabBar;

class ExpansionTreeBinding : public QObject {
    Q_OBJECT

public:
    explicit ExpansionTreeBinding(SettingsExpansion *page);

    /* The page has been rebuilt for the shown board. */
    void refresh();
    /* The page selected a row of the shown board, -1 for none. */
    void selected(int row);

private:
    void    show(int board, int row);
    void    updateAdd();
    void    addDevice();
    int     categoryPage() const; // Index in categoryPages, or -1.
    QString categoryToDo() const;
    bool    cardCategory() const;
    void    addBoard(QVector<Expansion::TreeEntry> &entries, int board, int parent);
    void    addMemory(QVector<Expansion::TreeEntry> &entries, SettingsMachine *machine, int parent);
    void    addPorts(QVector<Expansion::TreeEntry> &entries);
    void    addUsb(QVector<Expansion::TreeEntry> &entries);
    void    addPcmcia(QVector<Expansion::TreeEntry> &entries);
    void    addDrives(QVector<Expansion::TreeEntry> &entries);
    int     addOther(QVector<Expansion::TreeEntry> &entries, Expansion::TreeEntry entry, const char *target,
                     int index);

    /* An entry edited on another page: the target and row of
       Settings::showManagerProperty(), and the drive it is, if any. */
    struct Other {
        const char *target;
        int         index;
        const char *tab   = nullptr; // The tab to show on the page,
        const char *view  = nullptr; // or the DriveTreeView of a drive,
        int         drive = -1;      // and its slot there.
    };
    QVector<Other> others;
    void           open(const Other &other);
    /* Where the onboard devices go: the motherboard's first bus, and its
       ISA bus for the ports. Entry indices, 0 for the machine. */
    int systemNode = 0;
    int isaNode    = 0;
    /* The slot entry of each card, by its device, to hang its drives on. */
    QHash<const _device_ *, int> cardNodes;
    QHash<int, int>              lptNodes; // LPT port index -> entry index.
    bool                         echo = true;
    /* What Add does on a node, by its board and row: the free slots of a
       bus or the empty slot itself, or, where it is still to do, such as
       on a storage controller or the memory, a note saying so. */
    QHash<QPair<int, int>, QVector<int>> freeSlots;
    QHash<QPair<int, int>, QString>      toDo;
    QHash<QPair<int, int>, Other>        addOpens;   // Pages Add opens.
    QVector<QPair<int, int>>             emptySlots; // In the order shown.
    QPushButton                         *add = nullptr;

    SettingsExpansion     *page;
    Expansion::DeviceTree *tree;
    QTabBar               *tabs;
    QGroupBox             *group;
};

#endif
