/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Internal snapshots of a QCOW2 hard disk.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#ifndef QT_QCOW2SNAPSHOTDIALOG_HPP
#define QT_QCOW2SNAPSHOTDIALOG_HPP

#include <QDialog>

class QTableWidget;
class QPushButton;

class Qcow2SnapshotDialog : public QDialog {
    Q_OBJECT

public:
    Qcow2SnapshotDialog(int hddId, QWidget *parent = nullptr);

    /* Merges a QCOW2 hard disk into its parent image, after asking. */
    static void mergeIntoParent(int hddId, QWidget *parent);

private:
    void refresh();
    void take();
    void revert();
    void remove();
    void report(int result);

    int           hddId;
    QTableWidget *table;
    QPushButton  *revertButton;
    QPushButton  *deleteButton;
};

#endif
