/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          What the parts of the device tree's binding share.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#ifndef QT_EXPANSION_TREECOMMON_HPP
#define QT_EXPANSION_TREECOMMON_HPP

#include <QIcon>

#include "qt_expansion_treebinding.hpp"

namespace Expansion::Tree {

/* Rows of SettingsExpansion, see qt_expansion_treebinding.hpp. */
constexpr int CpuRow    = 0;
constexpr int MemoryRow = 1;
constexpr int FirstSlot = 2;

/* Rows of the buses and bridges, which the page has no row for: they
   select nothing. Each board counts down from its own hundred. */
constexpr int HeadingRow = -1000;

/* Rows of the ports and drives, which other pages edit: OtherRow - n is
   entry n of ExpansionTreeBinding::others. */
constexpr int OtherRow = -100000;

/* The drive lists, as the drive pages name them, and the category of
   their drives. */
struct DrivePage {
    const char  *view;
    const char  *target; // Of Settings::showManagerProperty().
    TreeCategory category;
    const char  *icon;
};
inline constexpr DrivePage drivePages[] = {
    { "treeView",       "Disks",  TreeCategory::Disks,     "hard_disk"               },
    { "treeViewFloppy", "Floppy", TreeCategory::Floppy,    "floppy_35"               },
    { "treeViewCDROM",  "CD",     TreeCategory::Cdrom,     "cdrom"                   },
    { "treeViewRDisk",  "RDisk",  TreeCategory::Removable, "other_removable_devices" },
    { "treeViewMO",     "MO",     TreeCategory::Mo,        "mo"                      },
    { "treeViewMD",     "MD",     TreeCategory::Md,        "md"                      },
    { "treeViewTape",   "Tape",   TreeCategory::Tape,      "tape"                    },
};

/* An icon of the settings pages. */
QIcon icon(const char *name);

}

#endif
