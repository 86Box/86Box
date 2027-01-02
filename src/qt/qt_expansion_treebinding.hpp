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
 *          In three parts: qt_expansion_treebinding.cpp follows the
 *          selection, qt_expansion_treeentries.cpp lists what the machine
 *          holds, and qt_expansion_treeactions.cpp adds, plugs in and
 *          removes. They alone read the internals of SettingsExpansion,
 *          and use no more than this:
 *
 *          - the members layout, children, hosts, active, tabs, boardGroup
 *            and the control of each assignment;
 *          - assignedName(), occupiedBay(), currentRow(), selectRow(),
 *            editRow(), removeSlot(), cardChoices(), chooseCard(),
 *            ensureCardPages() and showSlotContextMenu();
 *          - the layout's components and memoryPopulation() for the memory
 *            sockets;
 *          - the row numbers: 0 processor, 1 memory, 2 and up the slots of
 *            the shown board, then its components;
 *          - the object names expansionCanvas, a scroll area inside a
 *            group box with a vertical layout, and expansionMachine, the button that opens the Machine page;
 *          - three calls from SettingsExpansion: the constructor creates
 *            the binding, refresh() calls refresh(), selectRow() calls
 *            selected();
 *          - from the Machine page: comboBoxMachine, comboBoxCPU,
 *            comboBoxSpeed and spinBoxRAM;
 *          - Settings::currentMachine() and machine_chipset_description()
 *            of machine_table.c.
 *
 *          The ports and drives come from the pages that edit them, which
 *          the device tree layout builds on opening, and open there:
 *
 *          - from the Ports page: checkBoxSerial1-4, comboBoxCom1-4,
 *            checkBoxParallel1-4, comboBoxLpt1-4, comboBoxUsbCard,
 *            comboBoxUsbHub1..USB_HUB_MAX, comboBoxUsbMsd and the tab tabUsb;
 *          - from the Input page: comboBoxKeyboard, comboBoxMouse,
 *            comboBoxTablet, comboBoxJoystick0,
 *            pushButtonConfigureMouse and pushButtonConfigureTablet;
 *          - from the Storage controllers page: checkBoxCassette;
 *          - from the PCMCIA tab, tabPcmcia: comboBoxPcmciaController,
 *            and Settings::currentPcmciaCard();
 *          - the DriveTreeView of each drive page, by its object name,
 *            and Harddrives::ControllerGroups for the controller that
 *            owns each drive;
 *          - Harddrives::populateBusChannels() for the free places on a
 *            bus, and SettingsHarddisks::addDisk() and the DriveList of
 *            each drive page to fill them;
 *          - Settings::showManagerProperty() and openPageDialog() to edit
 *            them.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#ifndef QT_EXPANSION_TREEBINDING_HPP
#define QT_EXPANSION_TREEBINDING_HPP

#include <QHash>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QVector>

#include "qt_settings.hpp"
#include "qt_expansion_tree.hpp"

class SettingsExpansion;
struct _device_;
class QGroupBox;
class QMenu;
class QComboBox;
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

    /* The pages of Settings that category headings open. */
    enum Page { PageMachine = Settings::PAGE_MACHINE,
                PageDisplay = Settings::PAGE_DISPLAY,
                PageSound   = Settings::PAGE_SOUND,
                PageNetwork = Settings::PAGE_NETWORK,
                PageStorage = Settings::PAGE_STORAGE,
                PageOther   = Settings::PAGE_OTHER,
                PagePcmcia  = Settings::PAGE_PCMCIA };

    /* The kinds of port the tree itself plugs devices into. */
    enum Plug { PlugNone,
                PlugKeyboard,
                PlugMouse,
                PlugCom,
                PlugLpt,
                PlugGame,
                PlugUsb,
                PlugProcessor, // The coprocessors, chosen with the processor.
                PlugMemory,    // The memory, which has one editor for all its sockets.
                PlugInput };   // Any port that takes an input device.

private:
    struct Other;
    void    show(int board, int row);
    int     hostBoard() const;
    bool    keepsSelection(int row) const;
    void    updateButtons();
    void    addDevice();
    bool    onMemory() const;     // The memory, a socket or its heading is selected.
    bool    openCategory(); // The settings of the selected one, where Add has nothing to do.
    /* The board and row of a free slot that takes a card, or -1. */
    QPair<int, int> availableSlot(const QPair<int, int> &node) const;
    void    addBoard(QVector<Expansion::TreeEntry> &entries, int board, int parent);
    void    addMemory(QVector<Expansion::TreeEntry> &entries, int parent);
    void    addPorts(QVector<Expansion::TreeEntry> &entries);
    void    addOnboard(QVector<Expansion::TreeEntry> &entries);
    void    addUsb(QVector<Expansion::TreeEntry> &entries);
    void    addPcmcia(QVector<Expansion::TreeEntry> &entries);
    void    addDrives(QVector<Expansion::TreeEntry> &entries);
    /* A port, and one level down the device in it, if any. */
    int     addPort(QVector<Expansion::TreeEntry> &entries, const Expansion::TreeEntry &port,
                    const Expansion::TreeEntry &device, const Other &other);
    int     addOther(QVector<Expansion::TreeEntry> &entries, Expansion::TreeEntry entry, const char *target,
                     int index);

    /* An entry edited on another page: the target and row of
       Settings::showManagerProperty(). */
    struct Other {
        const char *target;
        int         index;
        const char *tab   = nullptr; // The tab to show on the page,
        const char *view  = nullptr; // or the DriveTreeView of a drive,
        int         drive = -1;      // and its slot there.
        int         bus   = -1;      // The place of a drive, or, without
        int         unit  = -1;      // a target, a free one to add it to.
        int         plug  = 0;       // A port devices plug into, see Plug,
        int         port  = 0;       // its number among those of its kind,
        QString     name  = { };     // and its name.
        QString     list  = { };     // The list that holds the device in it.
        bool        onUsb = false;   // The device is on the USB.
        bool        onPort = false;  // The device in a port, not the port.
    };
    QVector<Other> others;
    /* The ports that take an input device, with their icons. */
    QVector<QPair<Other, const char *>> inputPorts;
    void           open(const Other &other);
    void           openPage(const Other &other);
    bool           onNetwork(const Other &other) const;
    /* What fits a place or port: one list, for the menu and the dialog. */
    struct Choice;
    QVector<Choice> driveChoices(int bus, int unit) const;
    QVector<Choice> portChoices(const Other &port) const;
    int            pick(const QString &title, const QVector<Choice> &choices);
    QVector<Choice> choicesFor(const Other &other) const;
    QMenu         *choiceMenu(const Other &other);
    void           offer(const Other &other);
    void           take(const Other &other, const Choice &choice);
    Other          addTarget() const; // What Add offers for on the selected node, if not a card.
    bool           driveOnPort(int port) const;
    void           selectPlace(int bus, int unit, bool filled);
    void           selectPort(int plug, int port);
    QComboBox     *deviceList(const Other &other) const; // With a device in it that comes out.
    void           editDrive(const Other &other);
    void           removeDrive(const Other &other);
    bool           canRemove(int board, int row) const;
    void           removeDevice();
    void           showMenu(int board, int row, const QPoint &pos);
    /* Where the onboard devices go: the motherboard's first bus, and its
       ISA bus for the ports. Entry indices, 0 for the machine. */
    int systemNode = 0;
    int isaNode    = 0;
    /* The slot entry of each card, by device and instance, to hang its drives on. */
    QHash<QPair<const _device_ *, int>, int> cardNodes;
    QHash<int, int>                          lptNodes; // LPT port index -> entry index.
    bool                                     echo = true;
    /* What Add does on a node, by its board and row: the free slots of a
       bus or the empty slot itself, the memory, which has one editor for
       all its sockets, or a page to open or place for a drive. */
    QHash<QPair<int, int>, QVector<int>> freeSlots;
    QSet<QPair<int, int>>                busRows;
    QSet<QPair<int, int>>                memoryRows;
    QSet<QPair<int, int>>                cardRows; // Slots with a card that comes out.
    QHash<QPair<int, int>, Other>        addOpens;
    QVector<QPair<int, int>>             emptySlots; // In the order shown.
    QString                              memoryTotal;
    QPushButton                         *add    = nullptr;
    QPushButton                         *remove = nullptr;

    SettingsExpansion     *page;
    Expansion::DeviceTree *tree;
    QTabBar               *tabs;
    QGroupBox             *group;
};

#endif
