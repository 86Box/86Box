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

#include <QCoreApplication>
#include <QIcon>
#include <QString>
#include <QVector>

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

/* The categories of the category view: the icon of the heading, and what Add
   on it opens. The categories of cards, which open nothing here, add a card
   to the first slot that takes one instead; see Expansion::cardStyle(). */
struct Category {
    TreeCategory id;
    const char  *icon;
    const char  *target = nullptr; // Of Settings::showManagerProperty(),
    const char  *tab    = nullptr; // and the tab to open;
    const char  *view   = nullptr; // the drive list of a drive page,
    int          plug   = 0;       // or the port to offer devices for.
    int          page   = -1;      // The page the heading opens when Add has
                                   // nothing to do, with the tab above.
};
inline constexpr Category categories[] = {
    { TreeCategory::Motherboard, "machine", nullptr, "tabMachine", nullptr, 0, ExpansionTreeBinding::PageMachine },
    { TreeCategory::Processor, "processor", nullptr, "tabProcessor", nullptr, 0, ExpansionTreeBinding::PageMachine },
    { TreeCategory::Memory, "memory_module", nullptr, nullptr, nullptr, ExpansionTreeBinding::PlugMemory },
    { TreeCategory::Bridges, "isa_memory" },
    { TreeCategory::Display, "display", nullptr, "tabGeneral", nullptr, 0, ExpansionTreeBinding::PageDisplay },
    { TreeCategory::Sound, "sound", nullptr, "tabGeneral", nullptr, 0, ExpansionTreeBinding::PageSound },
    { TreeCategory::Capture, "video_input", nullptr, "tabVideoInput", nullptr, 0, ExpansionTreeBinding::PageDisplay },
    { TreeCategory::Network, "network", nullptr, nullptr, nullptr, 0, ExpansionTreeBinding::PageNetwork },
    { TreeCategory::Storage, "storage_controllers", nullptr, "tabGeneral", nullptr, 0, ExpansionTreeBinding::PageStorage },
    { TreeCategory::Disks, "hard_disk", "Disks", nullptr, "treeView" },
    { TreeCategory::Floppy, "floppy_35", "Floppy", nullptr, "treeViewFloppy" },
    { TreeCategory::Cdrom, "cdrom", "CD", nullptr, "treeViewCDROM" },
    { TreeCategory::Removable, "other_removable_devices", "RDisk", nullptr, "treeViewRDisk" },
    { TreeCategory::Mo, "mo", "MO", nullptr, "treeViewMO" },
    { TreeCategory::Md, "md", "MD", nullptr, "treeViewMD" },
    { TreeCategory::Tape, "tape", "Tape", nullptr, "treeViewTape" },
    { TreeCategory::Usb, "usb_port", "Serial", "tabUsb", nullptr, ExpansionTreeBinding::PlugUsb },
    { TreeCategory::Ports, "ports", "Serial" },
    { TreeCategory::Pcmcia, "pcmcia", "Pcmcia", "tabPcmcia", nullptr, 0, ExpansionTreeBinding::PagePcmcia },
    { TreeCategory::Input, "input_devices", "Mouse", nullptr, nullptr, ExpansionTreeBinding::PlugInput },
    { TreeCategory::Printers, ":/menuicons/qt/icons/documentation.ico", "Parallel" },
    { TreeCategory::Other, "other_peripherals", nullptr, "tabGeneral", nullptr, 0, ExpansionTreeBinding::PageOther },
};

/* What is known of a category, or nullptr. */
const Category *categoryOf(TreeCategory id);
/* The category of a device for a serial or parallel port, by its number. */
const Category *portCategory(int device);

/* A pointing device chosen on the Input page, and the serial port it
   takes, if any. */
struct Pointer {
    QString     name;
    bool        tablet;
    uint32_t    flags;
    int         port = -1;

    const char *target() const { return tablet ? "Tablet" : "Mouse"; } // Of Settings::showManagerProperty().
    const char *list() const { return tablet ? "comboBoxTablet" : "comboBoxMouse"; }
    const char *icon() const { return tablet ? "usb_tablet" : "usb_mouse"; }
};

/* The pointing devices chosen on the Input page. */
QVector<Pointer> pointers(QWidget *window);

/* An icon of the settings pages. */
QIcon icon(const char *name);

/* A place on a bus, with its role on an IDE cable, whichever kind of drive
   it holds. */
QString placeName(int bus, int unit);

}

#endif
