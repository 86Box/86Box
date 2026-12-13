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
#include "qt_selectableonlytreeview.hpp"

#include <QMouseEvent>

QModelIndex
SelectableOnlyTreeView::moveCursor(CursorAction cursorAction, Qt::KeyboardModifiers modifiers)
{
    const QModelIndex moved = QTreeView::moveCursor(cursorAction, modifiers);

    if (!moved.isValid() || (moved.flags() & Qt::ItemIsSelectable))
        return moved;

    bool down;
    switch (cursorAction) {
        case MoveDown:
        case MovePageDown:
        case MoveEnd:
        case MoveNext:
            down = true;
            break;
        case MoveUp:
        case MovePageUp:
        case MoveHome:
        case MovePrevious:
            down = false;
            break;
        default:
            /* Any other move onto such a row: stay. */
            return currentIndex();
    }

    /* Skip such rows the way the cursor went, or else back the other way
       (Home may land on a row that cannot be selected). */
    for (int pass = 0; pass < 2; pass++) {
        QModelIndex index = moved;
        while (index.isValid() && !(index.flags() & Qt::ItemIsSelectable))
            index = (down != (pass == 1)) ? indexBelow(index) : indexAbove(index);
        if (index.isValid())
            return index;
    }

    return currentIndex();
}

void
SelectableOnlyTreeView::mousePressEvent(QMouseEvent *event)
{
    const QModelIndex index = indexAt(event->pos());

    if (index.isValid() && !(index.flags() & Qt::ItemIsSelectable)) {
        setFocus(Qt::MouseFocusReason);
        event->accept();
        return;
    }

    QTreeView::mousePressEvent(event);
}

void
SelectableOnlyTreeView::mouseDoubleClickEvent(QMouseEvent *event)
{
    const QModelIndex index = indexAt(event->pos());

    if (index.isValid() && !(index.flags() & Qt::ItemIsSelectable)) {
        event->accept();
        return;
    }

    QTreeView::mouseDoubleClickEvent(event);
}
