/*
 * 86Box    Qt drive lists and per-drive properties.
 *
 *          This file is part of the 86Box distribution.
 *          SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QComboBox>
#include <QIcon>
#include <QTreeView>
#include <functional>

class QPushButton;
class QLabel;
class QHBoxLayout;

namespace Harddrives {

// The emulator uses the original row as a drive ID, including gaps in old configurations.
using Rollback = std::function<void()>;
using Snapshot = std::function<Rollback(int)>;

class DriveList final : public QObject {
public:
    using Types = std::function<void(QComboBox &, int)>;
    using Apply = std::function<void(const QModelIndex &, int, int, int)>;

    DriveList(QTreeView *view, QWidget *controls, const QString &title, int device,
              QComboBox *buses, Types types, Apply apply);
    std::function<void()> changed;
    Snapshot snapshot;
    std::function<void(QComboBox *, int, int)> restrictChannels;
    void refresh(bool editable = true);

private:
    void add();
    void remove();
    void track(const QModelIndex &index, bool active);

    QTreeView   *view;
    QString      title;
    int          device;
    QComboBox   *buses;
    Types        types;
    Apply        apply;
    QPushButton *create;
    QPushButton *erase;
    QLabel      *empty;
};

QIcon controllerIcon(int bus, bool unowned);
QLabel *setupDriveView(QTreeView *view, QWidget *controls, QHBoxLayout *actions, QPushButton *remove,
                       Snapshot snapshot, int device, QPushButton *create, QPushButton *existing = nullptr);
bool selectFreeChannel(QComboBox *channels, int bus);
}
