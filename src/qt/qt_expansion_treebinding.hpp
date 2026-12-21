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
 *          - the row numbers: 0 processor, 1 memory, 2 and up the slots of
 *            the shown board;
 *          - the object names expansionCanvas, a scroll area inside a
 *            group box with a vertical layout, and expansionBoards;
 *          - three calls from SettingsExpansion: the constructor creates
 *            the binding, refresh() calls refresh(), selectRow() calls
 *            selected();
 *          - from the Machine page: comboBoxMachine, comboBoxCPU,
 *            comboBoxSpeed and spinBoxRAM;
 *          - Settings::currentMachine() and machine_chipset_description()
 *            of machine_table.c.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#ifndef QT_EXPANSION_TREEBINDING_HPP
#define QT_EXPANSION_TREEBINDING_HPP

#include <QObject>
#include <QVector>

#include "qt_expansion_tree.hpp"

class SettingsExpansion;
class QGroupBox;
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
    void show(int board, int row);
    void addBoard(QVector<Expansion::TreeEntry> &entries, int board, int parent);

    SettingsExpansion     *page;
    Expansion::DeviceTree *tree;
    QTabBar               *tabs;
    QGroupBox             *group;
};

#endif
