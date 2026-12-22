/*
 * 86Box    Expansion card bindings shared by Settings and the VM Manager.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef QT_EXPANSION_CONTROLS_HPP
#define QT_EXPANSION_CONTROLS_HPP

#include <QByteArray>
#include <QColor>
#include <QString>
#include <QVector>

namespace Expansion {

inline constexpr char primaryVideoControl[] = "comboBoxVideo";
inline constexpr char voodooControl[]       = "checkBoxVoodoo";

enum class CardKind {
    Video,
    Voodoo,
    PowerVR,
    IBM8514,
    Xga,
    Da2,
    Capture,
    Sound,
    Midi,
    Network,
    HardDisk,
    Scsi,
    Floppy,
    CdInterface,
    Usb,
    Memory,
    Rom,
    Clock,
    Post,
    Key
};

struct CardBinding {
    CardKind    kind;
    QByteArray  name; // Settings object name and on-disk slot assignment ID.
    QByteArray  button;
    int         instance; // One-based for repeated selectors, zero for single devices.
    const char *target;   // VM Manager property link, if present.
    int         row;

    bool primaryVideo() const { return kind == CardKind::Video && instance == 1; }
    int  captureSlot() const { return kind == CardKind::Capture ? instance - 1 : -1; }
};

enum class TreeCategory {
    Uncategorized,
    Motherboard,
    Bridges,
    Processor,
    Memory,
    Display,
    Capture,
    Sound,
    Network,
    Storage,
    Disks,
    Floppy,
    Cdrom,
    Removable,
    Mo,
    Md,
    Tape,
    Input,
    Ports,
    Printers,
    Usb,
    Pcmcia,
    Other
};

struct CardStyle {
    const char  *category;
    TreeCategory treeCategory;
    const char  *icon;
    QColor       color;
    int          routingTab = -1;
};

const QVector<CardBinding> &cardBindings();
const CardBinding          *cardBinding(const QByteArray &name);
const CardBinding          *managerBinding(const QString &target, int row);
CardStyle                   cardStyle(CardKind kind);

} // namespace Expansion

#endif
