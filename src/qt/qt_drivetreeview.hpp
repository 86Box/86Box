/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          List of drives grouped by the controller that owns them.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#pragma once

#include <QList>
#include <QTreeView>

#include <functional>

class QLabel;
class QStandardItem;
class QStandardItemModel;

/**
 * @brief A list of drives, grouped under the controller that owns each one.
 *
 * The model is a QStandardItemModel. Each drive is a row whose first column
 * holds its bus (DataBus), channel (DataChannel) and slot (DataSlot): its
 * index in the emulator's drive array, which the grouping never changes.
 * regroup() puts the drives under group rows (DataGroup), which are bold,
 * span the columns and cannot be selected; the cursor skips them.
 */
class DriveTreeView : public QTreeView {
    Q_OBJECT

public:
    /** @brief Roles on the first column of a row. */
    enum Role {
        DataBus     = Qt::UserRole,     /**< Bus of a drive. */
        DataChannel = Qt::UserRole + 1, /**< Channel of a drive, or CHANNEL_NONE. */
        DataSlot    = Qt::UserRole + 32, /**< Index of a drive in its array. */
        DataGroup   = Qt::UserRole + 33  /**< Set on the group rows. */
    };

    explicit DriveTreeView(QWidget *parent = nullptr);

    /**
     * @brief Sets the kind of drive listed, DEV_*.
     *
     * A tape drive on a parallel port needs no bridge to be grouped.
     */
    void setDevice(int device) { deviceType = device; }
    int  device() const { return deviceType; }

    void                setModel(QAbstractItemModel *model) override;
    QStandardItemModel *driveModel() const;


    /** @brief The current drive at column 0, or an invalid index on a group row or none. */
    QModelIndex currentDrive() const;
    /** @brief Makes a drive current. */
    void setCurrentDrive(const QModelIndex &drive);
    /** @brief The drives at column 0 in the order shown, those not grouped yet last. */
    QList<QModelIndex> drives() const;
    /** @brief The drive in a slot, or an invalid index. */
    QModelIndex driveInSlot(int slot) const;
    /** @brief The lowest slot below count without a drive, or -1. */
    int freeSlot(int count) const;

    /**
     * @brief Adds a row for a drive at the end, outside the groups, until regroup().
     *
     * @return Its first column.
     */
    QModelIndex addDrive(int slot);
    /** @brief Removes a drive; the next one shown becomes current, or else the one before. */
    void removeDrive(const QModelIndex &drive);

    /**
     * @brief Puts each drive under the controller that owns its channel.
     *
     * Sorts the groups and the drives within them. The current drive stays
     * current. Does nothing if the tree already matches.
     */
    void regroup();
    /** @brief Whether regroup() is moving the rows: the current row changes mean nothing. */
    bool isRegrouping() const { return regrouping; }
    /** @brief Emits currentDriveChanged() for the current drive, to show its data again. */
    void refreshCurrent() { emit currentDriveChanged(currentDrive()); }
    /** @brief The room left between the rows and the list's right edge. */
    int rightMargin() const;
    /**
     * @brief Gives every cell of a drive's row the same tooltip.
     *
     * The text is asked for when the tooltip is shown, from the row's first
     * column, so it follows any change to the row; an empty text shows none.
     */
    void setRowToolTip(std::function<QString(const QModelIndex &)> text) { rowToolTip = std::move(text); }

signals:
    /** @brief Another drive, or none, became current; column 0, or an invalid index. */
    void currentDriveChanged(const QModelIndex &drive);
    /** @brief Edit the current drive, with the originating dialog as parent. */
    void propertiesRequested(QWidget *owner);

protected:
    void        drawRow(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QModelIndex moveCursor(CursorAction cursorAction, Qt::KeyboardModifiers modifiers) override;
    void        mousePressEvent(QMouseEvent *event) override;
    void        mouseDoubleClickEvent(QMouseEvent *event) override;
    bool        viewportEvent(QEvent *event) override;

private:
    void updatePlaceholder();
    void onCurrentRowChanged(const QModelIndex &current);

    QLabel        *placeholder;
    std::function<QString(const QModelIndex &)> rowToolTip;
    int            deviceType  = 0;
    bool           regrouping  = false;
};
