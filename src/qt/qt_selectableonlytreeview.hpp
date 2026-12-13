/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tree view whose cursor only lands on selectable rows.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#pragma once

#include <QTreeView>

/**
 * @brief A tree view whose cursor skips rows that cannot be selected.
 *
 * The keyboard moves past such rows, and clicks on them are ignored.
 */
class SelectableOnlyTreeView : public QTreeView {
    Q_OBJECT

public:
    using QTreeView::QTreeView;

protected:
    QModelIndex moveCursor(CursorAction cursorAction, Qt::KeyboardModifiers modifiers) override;
    void        mousePressEvent(QMouseEvent *event) override;
    void        mouseDoubleClickEvent(QMouseEvent *event) override;
};
