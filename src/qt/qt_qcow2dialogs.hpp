/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          QCOW2 hard disk tools: persistent dirty bitmaps and merging a
 *          disk into its parent image.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#ifndef QT_QCOW2DIALOGS_HPP
#define QT_QCOW2DIALOGS_HPP

#include <QDialog>

class QTableWidget;
class QPushButton;

/* Merges a QCOW2 hard disk into its parent image, after asking. */
void qcow2MergeIntoParent(int hddId, QWidget *parent);

/* Persistent dirty bitmaps of a QCOW2 hard disk. */
class Qcow2BitmapDialog : public QDialog {
    Q_OBJECT

public:
    Qcow2BitmapDialog(int hddId, QWidget *parent = nullptr);

private:
    void    refresh();
    QString selectedName() const;
    void    report(int result);

    int           hddId;
    QTableWidget *table;
    QPushButton  *removeButton;
    QPushButton  *toggleButton;
    QPushButton  *clearButton;
    QPushButton  *mergeButton;
};

#endif
