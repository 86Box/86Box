/*
 * 86Box    Qt drive lists and per-drive properties.
 *
 *          This file is part of the 86Box distribution.
 *          SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QComboBox>
#include <QModelIndex>
#include <functional>

class QPushButton;
class QHBoxLayout;
class DriveTreeView;

namespace Harddrives {

/** @brief Undoes what a Properties dialog changed outside the drive's row. */
using Rollback = std::function<void()>;
/** @brief Saves what a drive's Properties dialog may change outside its row, by slot. */
using Snapshot = std::function<Rollback(int slot)>;

/**
 * @brief The Add, Remove and Properties buttons of a removable drive list.
 *
 * A drive takes the lowest free slot; a floppy drive takes the drive line
 * picked, which is its slot.
 */
class DriveList final : public QObject {
    Q_OBJECT

public:
    /** @brief Lists the drive types for a bus in a box. */
    using Types = std::function<void(QComboBox &, int)>;
    /** @brief Fills a new drive's row: bus, channel and type. */
    using Apply = std::function<void(const QModelIndex &, int, int, int)>;

    /**
     * @param view     The list.
     * @param controls The page's controls for one drive, shown in the
     *                 Properties dialog.
     * @param title    Title of the Add dialog.
     * @param device   The kind of drive, DEV_*.
     * @param count    The number of slots.
     * @param buses    The page's bus box, or nullptr on the floppy page.
     */
    DriveList(DriveTreeView *view, QWidget *controls, const QString &title, int device, int count,
              QComboBox *buses, Types types, Apply apply);
    /** @brief After a drive was added, removed or put back by Cancel. */
    std::function<void()>                      changed;
    Snapshot                                   snapshot;
    std::function<void(QComboBox *, int, int)> restrictChannels;
    void                                       refresh(bool editable = true);

    // A motherboard header uses the same catalog and pending rows as the page.
    QString addTitle() const { return title; }
    QIcon addIcon() const;
    bool canAdd(int bus, int unit) const;
    bool canRemove() const;
    void add(QWidget *owner, int bus = -1, int unit = -1);
    void remove();

private:
    void track(const QModelIndex &index, bool active);

    DriveTreeView *view;
    QString        title;
    int            device;
    int            count;
    QComboBox     *buses;
    Types          types;
    Apply          apply;
    QPushButton   *create;
    QPushButton   *erase;
};

/**
 * @brief Moves a page's controls for one drive into a Properties dialog.
 *
 * Adds a Properties button at the end of the actions; double-clicking a
 * drive opens it too. Cancel puts back the drive's row, the channels in use
 * and, through snapshot, anything else the dialog changed.
 */
void setupDriveView(DriveTreeView *view, QWidget *controls, QHBoxLayout *actions, QPushButton *remove,
                    Snapshot snapshot, int device);
/**
 * @brief Selects the first channel in the box that can be picked.
 *
 * @return Whether there was one; on a bus with a single drive, whether it is free.
 */
bool selectFreeChannel(QComboBox *channels, int bus);
}
